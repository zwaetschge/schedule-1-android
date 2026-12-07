//! Clean-room parallel ARM64 AOT cross-compiler for Schedule I (`GameAssembly.dll`).
//!
//! Compiles Win64 x86-64 `.pdata` functions from the user's own local PC copy into
//! optimized `aarch64-linux-android` relocatable machine code (`s1jit-v1-aarch64-<sha16>.bin`)
//! so Self-Build AOT APKs boot with precompiled ARM64 code and automatic Lazy-JIT fallback
//! for any unharvested/dynamically reached function.

use s1jit::cache::{write_aot_bundle, CACHE_VERSION, FLAG_EH};
use s1jit::decoder::{decode_function, MappedPe};
use s1jit::lower::{aarch64_android_isa, compile_function_for_isa, CompiledCode};
use s1jit::sha256::sha256_hex_prefix;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::Mutex;
use std::time::Instant;

fn rd16(b: &[u8], off: usize) -> u16 {
    u16::from_le_bytes(b[off..off + 2].try_into().unwrap())
}
fn rd32(b: &[u8], off: usize) -> u32 {
    u32::from_le_bytes(b[off..off + 4].try_into().unwrap())
}
fn rd64(b: &[u8], off: usize) -> u64 {
    u64::from_le_bytes(b[off..off + 8].try_into().unwrap())
}

fn map_pe_image(dll_path: &Path) -> Result<(u64, Vec<u8>), String> {
    let raw = std::fs::read(dll_path)
        .map_err(|e| format!("failed to read {}: {e}", dll_path.display()))?;
    if raw.len() < 0x100 || &raw[0..2] != b"MZ" {
        return Err(format!("{} is not a valid PE file", dll_path.display()));
    }
    let pe = rd32(&raw, 0x3c) as usize;
    if pe + 24 + 112 > raw.len() || &raw[pe..pe + 4] != b"PE\0\0" {
        return Err("missing PE signature".to_string());
    }
    let num_sec = rd16(&raw, pe + 6) as usize;
    let opt_sz = rd16(&raw, pe + 20) as usize;
    let opt = pe + 24;
    if rd16(&raw, opt) != 0x20b {
        return Err("expected PE32+ (Win64) binary".to_string());
    }
    let img_base = rd64(&raw, opt + 24);
    let img_sz = rd32(&raw, opt + 56) as usize;
    let hdr_sz = rd32(&raw, opt + 60) as usize;

    let mut image = vec![0u8; img_sz];
    let copy_hdr = hdr_sz.min(raw.len()).min(img_sz);
    image[..copy_hdr].copy_from_slice(&raw[..copy_hdr]);

    let sec_off = opt + opt_sz;
    for i in 0..num_sec {
        let sh = sec_off + i * 40;
        if sh + 40 > raw.len() {
            break;
        }
        let va = rd32(&raw, sh + 12) as usize;
        let rsz = rd32(&raw, sh + 16) as usize;
        let rptr = rd32(&raw, sh + 20) as usize;
        if rsz > 0 && rptr + rsz <= raw.len() && va + rsz <= img_sz {
            image[va..va + rsz].copy_from_slice(&raw[rptr..rptr + rsz]);
        }
    }
    Ok((img_base, image))
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() < 3 {
        eprintln!(
            "Usage: {} <GameAssembly.dll | Schedule I dir> <out_dir> [--jobs N] [--limit N]",
            args[0]
        );
        std::process::exit(2);
    }
    let input = PathBuf::from(&args[1]);
    let dll_path = if input.is_dir() {
        input.join("GameAssembly.dll")
    } else {
        input
    };
    let out_dir = PathBuf::from(&args[2]);

    let mut jobs = std::thread::available_parallelism()
        .map(|n| n.get())
        .unwrap_or(4);
    let mut limit: Option<usize> = None;
    let mut i = 3;
    while i < args.len() {
        match args[i].as_str() {
            "--jobs" if i + 1 < args.len() => {
                jobs = args[i + 1].parse().unwrap_or(jobs).max(1);
                i += 2;
            }
            "--limit" if i + 1 < args.len() => {
                limit = args[i + 1].parse().ok();
                i += 2;
            }
            other => {
                eprintln!("Unknown argument: {other}");
                std::process::exit(2);
            }
        }
    }

    let t0 = Instant::now();
    let (img_base, image) = map_pe_image(&dll_path).unwrap_or_else(|e| {
        eprintln!("[s1-aot] ERROR: {e}");
        std::process::exit(1);
    });
    let pe_sha16 = sha256_hex_prefix(&image, 8);
    let pe = unsafe { MappedPe::from_memory(img_base, image.as_ptr(), image.len()) };

    let mut targets: Vec<(u64, bool)> = pe
        .pdata
        .iter()
        .map(|&(lo, _)| (lo, pe.is_eh_entry(lo)))
        .collect();
    targets.dedup_by_key(|t| t.0);
    if let Some(lim) = limit {
        targets.truncate(lim);
    }

    let total = targets.len();
    eprintln!(
        "[s1-aot] GameAssembly.dll base=0x{img_base:x} size=0x{:x} sha16={pe_sha16} funcs={total} jobs={jobs}",
        image.len()
    );

    let isa = aarch64_android_isa();
    let next_idx = AtomicUsize::new(0);
    let ok_count = AtomicUsize::new(0);
    let skip_count = AtomicUsize::new(0);
    let results: Mutex<Vec<(u64, u32, CompiledCode)>> = Mutex::new(Vec::with_capacity(total));

    std::thread::scope(|s| {
        for _ in 0..jobs {
            s.spawn(|| {
                let mut local: Vec<(u64, u32, CompiledCode)> = Vec::with_capacity(2048);
                loop {
                    let start = next_idx.fetch_add(128, Ordering::Relaxed);
                    if start >= total {
                        break;
                    }
                    let end = (start + 128).min(total);
                    for &(va, has_eh) in &targets[start..end] {
                        let Ok(decoded) = decode_function(&pe, va, 0) else {
                            skip_count.fetch_add(1, Ordering::Relaxed);
                            continue;
                        };
                        match compile_function_for_isa(&decoded, 0, true, isa) {
                            Ok(code) => {
                                let flags = if has_eh { FLAG_EH } else { 0 };
                                local.push((va, flags, code));
                                let done = ok_count.fetch_add(1, Ordering::Relaxed) + 1;
                                if done % 25_000 == 0 {
                                    eprintln!(
                                        "[s1-aot] progress: {done}/{total} ({:.1}%) in {:.1}s",
                                        (done as f64) * 100.0 / (total as f64),
                                        t0.elapsed().as_secs_f64()
                                    );
                                }
                            }
                            Err(_) => {
                                skip_count.fetch_add(1, Ordering::Relaxed);
                            }
                        }
                    }
                    if local.len() >= 4096 {
                        results.lock().unwrap().append(&mut local);
                    }
                }
                if !local.is_empty() {
                    results.lock().unwrap().append(&mut local);
                }
            });
        }
    });

    let mut compiled = results.into_inner().unwrap();
    compiled.sort_unstable_by_key(|r| r.0);

    let out_file = out_dir.join(format!("s1jit-v{CACHE_VERSION}-aarch64-{pe_sha16}.bin"));
    let bytes = write_aot_bundle(&out_file, image.len() as u64, &compiled).unwrap_or_else(|e| {
        eprintln!("[s1-aot] ERROR writing {}: {e}", out_file.display());
        std::process::exit(1);
    });

    eprintln!(
        "[s1-aot] DONE: compiled={} skipped={} (Lazy-JIT fallback) size={:.2} MiB time={:.1}s -> {}",
        compiled.len(),
        skip_count.load(Ordering::Relaxed),
        (bytes as f64) / (1024.0 * 1024.0),
        t0.elapsed().as_secs_f64(),
        out_file.display()
    );
}
