//! Clean-room `libs1jit.a` entrypoint: on-device x86-64 -> ARM64/x86-64 Cranelift JIT
//! for Schedule I's Win64 `GameAssembly.dll` (zero copyrighted game bytes or lifted code).

pub mod arena;
pub mod cache;
pub mod cpu;
pub mod decoder;
pub mod lower;
pub mod lower_ext;
pub mod memory;
pub mod sha256;

use crate::arena::{CodeTable, WxArena};
use crate::cache::{DiskCache, FLAG_EH};
use crate::cpu::*;
use crate::decoder::MappedPe;
use core::ffi::{c_char, c_void, CStr};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Mutex, OnceLock, RwLock};

static IDENTITY_MEM: AtomicBool = AtomicBool::new(true);

struct JitEngine {
    images: RwLock<Vec<MappedPe>>,
    nt_table: CodeTable,
    arena: WxArena,
    compile_lock: Mutex<()>,
    cache: RwLock<Option<DiskCache>>,
    compiled_count: AtomicU64,
    cache_loaded_count: AtomicU64,
}

impl JitEngine {
    fn new() -> Self {
        Self {
            images: RwLock::new(Vec::new()),
            nt_table: CodeTable::new(),
            arena: WxArena::new(),
            compile_lock: Mutex::new(()),
            cache: RwLock::new(None),
            compiled_count: AtomicU64::new(0),
            cache_loaded_count: AtomicU64::new(0),
        }
    }

    #[inline(always)]
    pub(crate) fn nt_fast_lookup(&self, target: u64) -> Option<(SeNtFn64, bool)> {
        if let Some(hit) = self.nt_table.get_tagged(target) {
            return Some(hit);
        }
        self.find_or_compile(target)
    }

    fn find_or_compile(&self, target: u64) -> Option<(SeNtFn64, bool)> {
        if let Some(hit) = self.nt_table.get_tagged(target) {
            return Some(hit);
        }

        let _guard = self.compile_lock.lock().unwrap();
        if let Some(hit) = self.nt_table.get_tagged(target) {
            return Some(hit);
        }

        let imgs = self.images.read().unwrap();
        let pe = imgs.iter().find(|p| p.contains_code(target))?;
        let has_eh = pe.is_eh_entry(target);

        let decoded = match decoder::decode_function(pe, target, 0) {
            Ok(d) => d,
            Err(e) => {
                eprintln!("[s1-jit] decode_err target=0x{target:x} err={e}");
                return None;
            }
        };

        let id_mem = IDENTITY_MEM.load(Ordering::Relaxed);
        let compiled = match std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
            lower::compile_function(&decoded, 0, id_mem)
        })) {
            Ok(Ok(c)) => c,
            Ok(Err(e)) => {
                eprintln!("[s1-jit] compile_err target=0x{target:x} err={e}");
                return None;
            }
            Err(_) => {
                eprintln!("[s1-jit] compile_panic target=0x{target:x}");
                return None;
            }
        };

        if let Ok(cache_guard) = self.cache.read() {
            if let Some(ref dc) = *cache_guard {
                let flags = if has_eh { FLAG_EH } else { 0 };
                dc.append(target, flags, &compiled);
            }
        }

        let mut patched = compiled.bytes;
        if let Err(e) = lower::patch_relocs(&mut patched, &compiled.relocs) {
            eprintln!("[s1-jit] reloc_err target=0x{target:x} err={e}");
            return None;
        }

        let ptr = match self.arena.emit_live(&patched) {
            Ok(p) => p,
            Err(e) => {
                eprintln!("[s1-jit] arena_err target=0x{target:x} err={e}");
                return None;
            }
        };

        let func: SeNtFn64 = unsafe { core::mem::transmute(ptr) };
        self.nt_table.insert_tagged(target, func, has_eh);
        let n = self.compiled_count.fetch_add(1, Ordering::Relaxed) + 1;
        if n <= 8 || (n & (n - 1)) == 0 {
            eprintln!(
                "[s1-jit] compiled count={n} target=0x{target:x} insns={} bytes={} eh={}",
                decoded.instructions.len(),
                patched.len(),
                has_eh as u8
            );
            if let Ok(cache_guard) = self.cache.read() {
                if let Some(ref dc) = *cache_guard {
                    dc.flush();
                }
            }
        }
        Some((func, has_eh))
    }
}

static ENGINE: OnceLock<JitEngine> = OnceLock::new();

fn engine() -> &'static JitEngine {
    ENGINE.get_or_init(JitEngine::new)
}

#[inline(always)]
pub(crate) fn nt_fast_lookup_global(entry: u64) -> Option<(SeNtFn64, bool)> {
    engine().nt_fast_lookup(entry)
}

#[no_mangle]
pub unsafe extern "C" fn s1_jit_set_eh_hook(eh_call_fn: *mut c_void) {
    memory::EH_CALL_HOOK.store(eh_call_fn, Ordering::Release);
}

#[no_mangle]
pub unsafe extern "C" fn s1_jit_init(
    image_base: u64,
    image_bytes: *const u8,
    image_size: usize,
    cache_dir: *const c_char,
    identity_mem: i32,
) -> i32 {
    if image_bytes.is_null() || image_size == 0 {
        return -1;
    }
    IDENTITY_MEM.store(identity_mem != 0, Ordering::Relaxed);
    let eng = engine();
    let pe = MappedPe::from_memory(image_base, image_bytes, image_size);
    let pe_slice = core::slice::from_raw_parts(image_bytes, image_size);
    let pe_sha16 = sha256::sha256_hex_prefix(pe_slice, 8);

    memory::JIT_CODE_LO.store(pe.code_lo, Ordering::Release);
    memory::JIT_CODE_HI.store(pe.code_hi, Ordering::Release);

    eng.nt_table.clear();
    let cache_dir_str = if !cache_dir.is_null() {
        CStr::from_ptr(cache_dir).to_str().unwrap_or("")
    } else {
        ""
    };
    let (dc, loaded) = if identity_mem != 0 {
        DiskCache::open_and_load(
            cache_dir_str,
            &pe_sha16,
            image_size as u64,
            &eng.arena,
            &eng.nt_table,
        )
    } else {
        (None, 0)
    };
    eng.cache_loaded_count.store(loaded as u64, Ordering::Relaxed);
    *eng.cache.write().unwrap() = dc;

    eprintln!(
        "[s1-jit] init base=0x{:x} size=0x{:x} code=0x{:x}..0x{:x} pdata={} eh={} cached={} id_mem={} sha16={}",
        pe.base,
        pe.size,
        pe.code_lo,
        pe.code_hi,
        pe.pdata.len(),
        pe.eh_funcs.len(),
        loaded,
        identity_mem,
        pe_sha16
    );
    let mut imgs = eng.images.write().unwrap();
    imgs.clear();
    imgs.push(pe);
    0
}

#[no_mangle]
pub unsafe extern "C" fn s1_jit_call(c: *mut SeCpu, mut target: u64) -> i32 {
    if c.is_null() {
        return SE_TARGET;
    }
    let eng = engine();
    loop {
        let Some((func, has_eh)) = eng.nt_fast_lookup(target) else {
            return -999; // Not inside PE code section -> let C shim handle thunks/imports
        };
        let rc = memory::invoke_jit(c, target, func, has_eh);
        if rc == SE_TAIL_PENDING && (*c).error == SE_OK {
            let lo = memory::JIT_CODE_LO.load(Ordering::Relaxed);
            let hi = memory::JIT_CODE_HI.load(Ordering::Relaxed);
            target = (*c).rip;
            if target >= lo && target < hi {
                continue;
            }
            return SE_TAIL_PENDING;
        }
        return rc;
    }
}

#[no_mangle]
pub unsafe extern "C" fn s1_jit_flush_cache() {
    if let Ok(cache_guard) = engine().cache.read() {
        if let Some(ref dc) = *cache_guard {
            dc.flush();
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn s1_jit_stats(compiled_out: *mut u64, cached_out: *mut u64) {
    let eng = engine();
    if !compiled_out.is_null() {
        *compiled_out = eng.compiled_count.load(Ordering::Relaxed);
    }
    if !cached_out.is_null() {
        *cached_out = eng.cache_loaded_count.load(Ordering::Relaxed);
    }
}
