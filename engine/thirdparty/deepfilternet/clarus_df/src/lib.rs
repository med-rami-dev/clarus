//! Clarus: a small C interface to DeepFilterNet 3 (libDF + tract).
//!
//! Differences from libDF's own capi: the model is built into the library (no
//! file to ship or find), and every call catches Rust panics, so a problem in
//! the model can never take the audio engine down. A call that fails returns
//! an error value and the engine falls back to RNNoise.

use std::panic::{catch_unwind, AssertUnwindSafe};

use df::tract::{DfParams, DfTract, RuntimeParams};
use ndarray::prelude::*;

static MODEL: &[u8] = include_bytes!("../../models/DeepFilterNet3_onnx.tar.gz");

pub struct ClarusDf {
    m: DfTract,
    broken: bool,
}

/// Loads the built-in model. Returns null on failure.
/// `atten_lim_db`: how far the noise may be turned down (100 = no limit).
#[no_mangle]
pub extern "C" fn clarus_df_create(atten_lim_db: f32) -> *mut ClarusDf {
    let r = catch_unwind(AssertUnwindSafe(|| -> Option<Box<ClarusDf>> {
        // libDF skips its second stage above 20 dB local SNR and both stages above
        // 30 dB. Going in and out of those shortcuts within a word cut
        // speech, so both stages always run (only the "nothing but noise"
        // threshold, -10 dB, is kept).
        let rp = RuntimeParams::default_with_ch(1)
            .with_atten_lim(atten_lim_db)
            .with_thresholds(-10., 100., 100.);
        let dp = DfParams::from_bytes(MODEL).ok()?;
        let m = DfTract::new(dp, &rp).ok()?;
        Some(Box::new(ClarusDf { m, broken: false }))
    }));
    match r {
        Ok(Some(b)) => Box::into_raw(b),
        _ => std::ptr::null_mut(),
    }
}

/// Samples per call (480 at 48 kHz). 0 for a null state.
#[no_mangle]
pub extern "C" fn clarus_df_frame_length(st: *const ClarusDf) -> usize {
    match unsafe { st.as_ref() } {
        Some(s) => s.m.hop_size,
        None => 0,
    }
}

/// The model's sample rate (48000).
#[no_mangle]
pub extern "C" fn clarus_df_sample_rate(st: *const ClarusDf) -> usize {
    match unsafe { st.as_ref() } {
        Some(s) => s.m.sr,
        None => 0,
    }
}

/// Delay the model adds, in samples, on top of one frame of buffering.
#[no_mangle]
pub extern "C" fn clarus_df_lookahead(st: *const ClarusDf) -> usize {
    match unsafe { st.as_ref() } {
        Some(s) => s.m.lookahead * s.m.hop_size,
        None => 0,
    }
}

#[no_mangle]
pub extern "C" fn clarus_df_set_atten_lim(st: *mut ClarusDf, lim_db: f32) {
    if let Some(s) = unsafe { st.as_mut() } {
        let _ = catch_unwind(AssertUnwindSafe(|| s.m.set_atten_lim(lim_db)));
    }
}

#[no_mangle]
pub extern "C" fn clarus_df_set_post_filter_beta(st: *mut ClarusDf, beta: f32) {
    if let Some(s) = unsafe { st.as_mut() } {
        let _ = catch_unwind(AssertUnwindSafe(|| s.m.set_pf_beta(beta)));
    }
}

/// Cleans one frame of `clarus_df_frame_length` samples (full scale is 1.0).
/// Returns the local SNR in dB, or -1000 if processing failed (the output is
/// then a copy of the input, and every later call does the same).
#[no_mangle]
pub extern "C" fn clarus_df_process(st: *mut ClarusDf, input: *const f32, output: *mut f32) -> f32 {
    let s = match unsafe { st.as_mut() } {
        Some(s) => s,
        None => return -1000.0,
    };
    let n = s.m.hop_size;
    if input.is_null() || output.is_null() {
        return -1000.0;
    }
    let inp = unsafe { std::slice::from_raw_parts(input, n) };
    let out = unsafe { std::slice::from_raw_parts_mut(output, n) };
    if s.broken {
        out.copy_from_slice(inp);
        return -1000.0;
    }
    let r = catch_unwind(AssertUnwindSafe(|| {
        let i = ArrayView2::from_shape((1, n), inp).unwrap();
        let o = ArrayViewMut2::from_shape((1, n), out).unwrap();
        s.m.process(i, o)
    }));
    match r {
        Ok(Ok(lsnr)) => lsnr,
        _ => {
            s.broken = true;
            unsafe { std::slice::from_raw_parts_mut(output, n) }.copy_from_slice(inp);
            -1000.0
        }
    }
}

#[no_mangle]
pub extern "C" fn clarus_df_free(st: *mut ClarusDf) {
    if !st.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| unsafe { drop(Box::from_raw(st)) }));
    }
}
