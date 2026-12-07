//! Persistent ASLR-safe on-device relocatable JIT code cache (`<data_dir>/../jit_cache/`).
//!
//! Format: append-only binary log `<cache_dir>/s1jit-v1-<arch>-<pe_sha16>.bin`.
//! Uses `BufReader` + bulk RW->RX WxArena slab loading on startup and a 256 KiB `BufWriter`
//! during runtime compilation so warm boots load tens of thousands of ARM64 functions in ~50 ms.

use crate::arena::{CodeTable, WxArena};
use crate::cpu::SeNtFn64;
use crate::lower::{patch_relocs, CompiledCode};
use crate::memory::HELPER_COUNT;
use std::fs::{self, File, OpenOptions};
use std::io::{BufReader, BufWriter, Read, Seek, SeekFrom, Write};
use std::path::PathBuf;
use std::sync::Mutex;

pub const CACHE_MAGIC: &[u8; 8] = b"S1JIT001";
pub const CACHE_VERSION: u32 = 1;
pub const RECORD_MAGIC: u32 = 0x5245_4331; // "REC1"

pub const FLAG_EH: u32 = 4;

/// Write a complete ASLR-safe relocatable ARM64 AOT cache file compatible with `open_and_load()`.
pub fn write_aot_bundle(
    out_path: &std::path::Path,
    pe_size: u64,
    records: &[(u64, u32, CompiledCode)],
) -> std::io::Result<u64> {
    if let Some(parent) = out_path.parent() {
        fs::create_dir_all(parent)?;
    }
    let tmp = out_path.with_extension("bin.tmp");
    let file = File::create(&tmp)?;
    let mut w = BufWriter::with_capacity(4 * 1024 * 1024, file);
    let mut hdr = [0u8; 24];
    hdr[0..8].copy_from_slice(CACHE_MAGIC);
    hdr[8..12].copy_from_slice(&CACHE_VERSION.to_le_bytes());
    hdr[12..16].copy_from_slice(&(HELPER_COUNT as u32).to_le_bytes());
    hdr[16..24].copy_from_slice(&pe_size.to_le_bytes());
    w.write_all(&hdr)?;
    let mut total = 24u64;
    for (va, flags, compiled) in records {
        let mut rh = [0u8; 24];
        rh[0..4].copy_from_slice(&RECORD_MAGIC.to_le_bytes());
        rh[4..12].copy_from_slice(&va.to_le_bytes());
        rh[12..16].copy_from_slice(&flags.to_le_bytes());
        rh[16..20].copy_from_slice(&(compiled.bytes.len() as u32).to_le_bytes());
        rh[20..24].copy_from_slice(&(compiled.relocs.len() as u32).to_le_bytes());
        w.write_all(&rh)?;
        for &(off, id) in &compiled.relocs {
            let mut rb = [0u8; 8];
            rb[0..4].copy_from_slice(&off.to_le_bytes());
            rb[4..6].copy_from_slice(&id.to_le_bytes());
            w.write_all(&rb)?;
        }
        w.write_all(&compiled.bytes)?;
        total += 24 + (compiled.relocs.len() as u64) * 8 + (compiled.bytes.len() as u64);
    }
    w.flush()?;
    drop(w);
    fs::rename(&tmp, out_path)?;
    Ok(total)
}

pub struct DiskCache {
    path: PathBuf,
    writer: Mutex<Option<BufWriter<File>>>,
}

impl DiskCache {
    pub fn open_and_load(
        cache_dir: &str,
        pe_sha16: &str,
        pe_size: u64,
        arena: &WxArena,
        nt_table: &CodeTable,
    ) -> (Option<Self>, usize) {
        if cache_dir.is_empty() {
            return (None, 0);
        }
        let dir = PathBuf::from(cache_dir);
        if fs::create_dir_all(&dir).is_err() {
            return (None, 0);
        }
        let arch = if cfg!(target_arch = "aarch64") {
            "aarch64"
        } else if cfg!(target_arch = "x86_64") {
            "x86_64"
        } else {
            "other"
        };
        let path = dir.join(format!("s1jit-v{CACHE_VERSION}-{arch}-{pe_sha16}.bin"));

        let mut loaded = 0usize;
        let mut valid_len = 0u64;
        let mut header_ok = false;

        if let Ok(raw_f) = File::open(&path) {
            let mut f = BufReader::with_capacity(512 * 1024, raw_f);
            let mut hdr = [0u8; 24];
            if f.read_exact(&mut hdr).is_ok()
                && &hdr[0..8] == CACHE_MAGIC
                && u32::from_le_bytes(hdr[8..12].try_into().unwrap()) == CACHE_VERSION
                && u32::from_le_bytes(hdr[12..16].try_into().unwrap()) == HELPER_COUNT as u32
                && u64::from_le_bytes(hdr[16..24].try_into().unwrap()) == pe_size
            {
                header_ok = true;
                valid_len = 24;
                let mut bulk = arena.begin_bulk();
                let mut rec_hdr = [0u8; 24];
                let mut rel_buf = Vec::new();
                let mut code_buf = Vec::new();
                let mut relocs = Vec::new();
                while f.read_exact(&mut rec_hdr).is_ok() {
                    let rmagic = u32::from_le_bytes(rec_hdr[0..4].try_into().unwrap());
                    if rmagic != RECORD_MAGIC {
                        break;
                    }
                    let va = u64::from_le_bytes(rec_hdr[4..12].try_into().unwrap());
                    let flags = u32::from_le_bytes(rec_hdr[12..16].try_into().unwrap());
                    let code_len = u32::from_le_bytes(rec_hdr[16..20].try_into().unwrap()) as usize;
                    let reloc_count = u32::from_le_bytes(rec_hdr[20..24].try_into().unwrap()) as usize;
                    if code_len == 0 || code_len > 4 * 1024 * 1024 || reloc_count > 65536 {
                        break;
                    }
                    rel_buf.resize(reloc_count * 8, 0);
                    if f.read_exact(&mut rel_buf).is_err() {
                        break;
                    }
                    code_buf.resize(code_len, 0);
                    if f.read_exact(&mut code_buf).is_err() {
                        break;
                    }
                    relocs.clear();
                    relocs.reserve(reloc_count);
                    for i in 0..reloc_count {
                        let off = u32::from_le_bytes(rel_buf[i * 8..i * 8 + 4].try_into().unwrap());
                        let id = u16::from_le_bytes(rel_buf[i * 8 + 4..i * 8 + 6].try_into().unwrap());
                        relocs.push((off, id));
                    }
                    if patch_relocs(&mut code_buf, &relocs).is_err() {
                        break;
                    }
                    let Ok(ptr) = bulk.emit_bulk(&code_buf) else {
                        break;
                    };
                    let func: SeNtFn64 = unsafe { core::mem::transmute(ptr) };
                    let has_eh = (flags & FLAG_EH) != 0;
                    nt_table.insert_tagged(va, func, has_eh);
                    loaded += 1;
                    valid_len += 24 + (reloc_count as u64) * 8 + (code_len as u64);
                }
                let _ = bulk.finish();
            }
        }

        let writer = if header_ok {
            let mut f = OpenOptions::new().read(true).write(true).open(&path).ok();
            if let Some(ref mut file) = f {
                let _ = file.set_len(valid_len);
                let _ = file.seek(SeekFrom::End(0));
            }
            f.map(|file| BufWriter::with_capacity(256 * 1024, file))
        } else {
            let mut f = OpenOptions::new()
                .create(true)
                .truncate(true)
                .write(true)
                .open(&path)
                .ok();
            if let Some(ref mut file) = f {
                let mut hdr = [0u8; 24];
                hdr[0..8].copy_from_slice(CACHE_MAGIC);
                hdr[8..12].copy_from_slice(&CACHE_VERSION.to_le_bytes());
                hdr[12..16].copy_from_slice(&(HELPER_COUNT as u32).to_le_bytes());
                hdr[16..24].copy_from_slice(&pe_size.to_le_bytes());
                if file.write_all(&hdr).is_err() {
                    f = None;
                }
            }
            f.map(|file| BufWriter::with_capacity(256 * 1024, file))
        };

        eprintln!(
            "[s1-jit] cache path={} loaded={} bytes={}",
            path.display(),
            loaded,
            valid_len
        );

        (
            Some(Self {
                path,
                writer: Mutex::new(writer),
            }),
            loaded,
        )
    }

    pub fn append(&self, va: u64, flags: u32, unpatched: &CompiledCode) {
        let Ok(mut guard) = self.writer.lock() else {
            return;
        };
        let Some(ref mut f) = *guard else {
            return;
        };
        let mut hdr = [0u8; 24];
        hdr[0..4].copy_from_slice(&RECORD_MAGIC.to_le_bytes());
        hdr[4..12].copy_from_slice(&va.to_le_bytes());
        hdr[12..16].copy_from_slice(&flags.to_le_bytes());
        hdr[16..20].copy_from_slice(&(unpatched.bytes.len() as u32).to_le_bytes());
        hdr[20..24].copy_from_slice(&(unpatched.relocs.len() as u32).to_le_bytes());
        if f.write_all(&hdr).is_err() {
            *guard = None;
            return;
        }
        for &(off, id) in &unpatched.relocs {
            let mut rec = [0u8; 8];
            rec[0..4].copy_from_slice(&off.to_le_bytes());
            rec[4..6].copy_from_slice(&id.to_le_bytes());
            if f.write_all(&rec).is_err() {
                *guard = None;
                return;
            }
        }
        if f.write_all(&unpatched.bytes).is_err() {
            *guard = None;
        }
    }

    pub fn flush(&self) {
        if let Ok(mut guard) = self.writer.lock() {
            if let Some(ref mut f) = *guard {
                let _ = f.flush();
            }
        }
    }

    pub fn path(&self) -> &PathBuf {
        &self.path
    }
}
