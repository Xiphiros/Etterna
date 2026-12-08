pub mod dan_format;
pub mod polaris;
pub mod proj7k;

use std::panic::{catch_unwind, AssertUnwindSafe};
use std::slice;

use dan_core::ManiaNote;
use leoblack_parser::OsuFileParser;
use leoblack_rework::{calculate_sunny, calculate_sunny_window, OdFlag, TypeBreakdown};
use ln_skill::{analyze_ln_ssr, ln_skill_display_values, prism_ln_skill, LnMap, LnSkillOptions};
use prism::{analyze_prism, is_prism_key_count, PrismOptions, PrismResult};

use crate::dan_format::{format_from_band_label, format_from_dan_calc, FormattedDan};

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct MkcNoteEvent {
    pub col: i32,
    pub head_ms: f64,
    pub tail_ms: f64,
    pub is_hold: u8,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct MkcRateRow {
    pub overall: f32,
    pub axes: [f32; 8],
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct MkcSweep14Result {
    pub valid: u8,
    pub ln_ratio: f64,
    pub rates: [MkcRateRow; 14],
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct MkcDanHalf {
    pub has_value: u8,
    pub raw_level: f64,
    pub clear_floor: f64,
    pub symbol_key: [u8; 32],
    pub display_symbol: [u8; 32],
    pub modifier: [u8; 8],
    pub full_title: [u8; 96],
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct MkcDanResult {
    pub valid: u8,
    pub show_ln: u8,
    pub category: [u8; 8],
    pub ln_ratio: f64,
    pub sunny_sr: f64,
    pub ln_sr: f64,
    pub regular_dan: MkcDanHalf,
    pub ln_dan: MkcDanHalf,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct MkcProj7kSingle {
    pub valid: u8,
    pub thumb_right: u8,
    pub total_d: f64,
    pub total_stars: f64,
    pub level: f64,
    pub skill_stars: [f64; 8],
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct MkcPolarisOsuResult {
    pub valid: u8,
    pub show_ln: u8,
    pub sunny_sr: f64,
    pub ln_sr: f64,
    pub ln_ratio: f64,
    pub rc_level: f64,
    pub ln_level: f64,
    pub rc_in_range: u8,
    pub ln_in_range: u8,
    pub est_diff: [u8; 96],
}

fn copy_cstr<const N: usize>(src: &str) -> [u8; N] {
    let mut buf = [0u8; N];
    let bytes = src.as_bytes();
    let max_len = N.saturating_sub(1);
    let mut len = bytes.len().min(max_len);
    while len > 0 && !src.is_char_boundary(len) {
        len -= 1;
    }
    buf[..len].copy_from_slice(&bytes[..len]);
    buf
}

fn empty_dan_half() -> MkcDanHalf {
    MkcDanHalf {
        has_value: 0,
        raw_level: 0.0,
        clear_floor: 0.0,
        symbol_key: [0; 32],
        display_symbol: [0; 32],
        modifier: [0; 8],
        full_title: [0; 96],
    }
}

fn pack_dan_half(d: &FormattedDan) -> MkcDanHalf {
    if !d.has_value {
        return empty_dan_half();
    }
    MkcDanHalf {
        has_value: 1,
        raw_level: if d.raw_level.is_finite() { d.raw_level } else { 0.0 },
        clear_floor: d.clear_floor,
        symbol_key: copy_cstr(&d.symbol_key),
        display_symbol: copy_cstr(&d.display_symbol),
        modifier: copy_cstr(&d.modifier),
        full_title: copy_cstr(&d.full_title),
    }
}

fn classify_category(ln_ratio: f64, tb: Option<TypeBreakdown>) -> &'static str {
    if !ln_ratio.is_finite() || ln_ratio <= 0.15 {
        return "RC";
    }
    if let Some(b) = tb {
        if b.ln > 0 && b.ln >= b.hb && b.ln >= b.mix {
            return "LN";
        }
        if b.hb > 0 && b.hb >= b.mix {
            return "HB";
        }
        if b.mix > 0 {
            return "Mix";
        }
    }
    if ln_ratio >= 0.9 { "LN" } else { "Mix" }
}

const MAX_CHART_TIME_MS: f64 = 2.0e8;

fn format_ms(v: f64) -> String {
    if v.is_finite() && v.abs() < 1.0e15 && v.fract() == 0.0 {
        format!("{}", v as i64)
    } else if v.is_finite() {
        format!("{v:.3}")
    } else {
        "0".to_string()
    }
}

fn sanitize_ffi_notes(key_count: i32, notes: &[MkcNoteEvent]) -> Option<Vec<MkcNoteEvent>> {
    if !(1..=32).contains(&key_count) || notes.is_empty() {
        return None;
    }
    let mut filtered = Vec::with_capacity(notes.len());
    let mut min_head = 0.0f64;
    for &n in notes {
        if n.col < 0 || n.col >= key_count || !n.head_ms.is_finite() {
            continue;
        }
        let is_hold = n.is_hold != 0 && n.tail_ms.is_finite() && n.tail_ms > n.head_ms;
        if n.head_ms < min_head {
            min_head = n.head_ms;
        }
        filtered.push(MkcNoteEvent {
            col: n.col,
            head_ms: n.head_ms,
            tail_ms: if is_hold { n.tail_ms } else { n.head_ms },
            is_hold: if is_hold { 1 } else { 0 },
        });
    }
    if filtered.is_empty() {
        return None;
    }
    let shift = if min_head < 0.0 { -min_head } else { 0.0 };
    for n in &mut filtered {
        n.head_ms += shift;
        if !n.head_ms.is_finite() || n.head_ms > MAX_CHART_TIME_MS {
            return None;
        }
        if n.is_hold != 0 {
            n.tail_ms += shift;
            if !n.tail_ms.is_finite() || n.tail_ms > MAX_CHART_TIME_MS {
                return None;
            }
            if n.tail_ms <= n.head_ms {
                n.is_hold = 0;
                n.tail_ms = n.head_ms;
            }
        } else {
            n.tail_ms = n.head_ms;
        }
    }
    Some(filtered)
}

pub fn notes_to_osu_text(key_count: i32, notes: &[MkcNoteEvent], od: f64) -> String {
    let mut s = String::with_capacity(256 + notes.len() * 32);
    s.push_str("osu file format v14\n\n[General]\nMode: 3\n\n[Metadata]\nTitle:Chart\nVersion:Diff\n\n");
    s.push_str(&format!("[Difficulty]\nCircleSize:{key_count}\nOverallDifficulty:{od:.4}\n\n"));
    s.push_str("[TimingPoints]\n0,500,4,1,0,100,1,0\n\n[HitObjects]\n");
    let kf = key_count as f64;
    for n in notes {
        let x = ((n.col as f64 + 0.5) * 512.0 / kf).floor() as i32;
        let h = format_ms(n.head_ms);
        if n.is_hold != 0 && n.tail_ms > n.head_ms {
            let t = format_ms(n.tail_ms);
            s.push_str(&format!("{x},192,{h},128,0,{t}:0:0:0:0:\n"));
        } else {
            s.push_str(&format!("{x},192,{h},1,0,0:0:0:0:\n"));
        }
    }
    s
}

fn notes_ln_ratio(notes: &[MkcNoteEvent]) -> f64 {
    if notes.is_empty() {
        return 0.0;
    }
    let holds = notes.iter().filter(|n| n.is_hold != 0 && n.tail_ms > n.head_ms).count();
    holds as f64 / notes.len() as f64
}

#[inline]
fn normalize_od(od: f64) -> f64 {
    if !od.is_finite() || od < 0.0 {
        8.0
    } else {
        od.clamp(0.0, 20.0)
    }
}

#[inline]
fn finite_or_zero(v: f64) -> f64 {
    if v.is_finite() { v } else { 0.0 }
}

fn empty_sweep_result() -> MkcSweep14Result {
    MkcSweep14Result {
        valid: 0,
        ln_ratio: 0.0,
        rates: [MkcRateRow::default(); 14],
    }
}

fn empty_dan_result() -> MkcDanResult {
    MkcDanResult {
        valid: 0,
        show_ln: 0,
        category: [0; 8],
        ln_ratio: 0.0,
        sunny_sr: 0.0,
        ln_sr: 0.0,
        regular_dan: empty_dan_half(),
        ln_dan: empty_dan_half(),
    }
}

fn pack_prism_row(pr: &PrismResult, disp_vals: &[(String, f64)]) -> MkcRateRow {
    let g = |name: &str| -> f32 {
        disp_vals
            .iter()
            .find(|(k, _)| k == name)
            .map_or(0.0, |&(_, v)| finite_or_zero(v) as f32)
    };
    MkcRateRow {
        overall: finite_or_zero(pr.overall()) as f32,
        axes: [
            g("Jumpstream"), // Chordstream
            g("Handstream"), // Bracket
            g("Chordjack"),  // Jack (merged single+chord jack)
            g("Technical"),  // Tech
            g("Speed"),      // Delay / Speed
            g("LN"),         // LN
            g("Stream"),     // Stream
            g("Chordjack"),  // Chordjack
        ],
    }
}

fn sweep_14_rates_inner(key_count: i32, notes: &[MkcNoteEvent], od: f64) -> MkcSweep14Result {
    let od = normalize_od(od);
    let mut out = empty_sweep_result();
    let Some(clean) = sanitize_ffi_notes(key_count, notes) else {
        return out;
    };
    out.ln_ratio = notes_ln_ratio(&clean);
    if is_prism_key_count(key_count) {
        let mania_notes: Vec<ManiaNote> = clean
            .iter()
            .map(|n| {
                let hold = n.is_hold != 0 && n.tail_ms > n.head_ms;
                ManiaNote { column: n.col, time: n.head_ms, end_time: if hold { n.tail_ms } else { n.head_ms }, is_hold: hold }
            })
            .collect();
        let ln_map = LnMap { notes: &mania_notes, key_count, od };
        let mut any_valid = false;
        for idx in 0..14 {
            let rate = (7 + idx) as f64 / 10.0;
            let opts = PrismOptions { rate: Some(rate), od: Some(od), goal: None, overall_only: false };
            if let Some(pr) = analyze_prism(&mania_notes, key_count, od, &opts) {
                let base_vals: Vec<(String, f64)> = pr.values.iter().map(|&(k, v)| (k.to_string(), v)).collect();
                let disp_vals = match prism_ln_skill(&ln_map, &LnSkillOptions { rate: Some(rate), od: Some(od), ..Default::default() }) {
                    Some(sk) => ln_skill_display_values(&sk, &base_vals),
                    None => base_vals,
                };
                out.rates[idx] = pack_prism_row(&pr, &disp_vals);
                any_valid = true;
            }
        }
        if any_valid {
            out.valid = 1;
        }
    }
    out
}

fn eval_ssr_inner(
    key_count: i32,
    notes: &[MkcNoteEvent],
    rate: f64,
    od: f64,
    goal: f64,
) -> Option<MkcRateRow> {
    let clean = sanitize_ffi_notes(key_count, notes)?;
    let eff_rate = if rate.is_finite() && rate > 0.0 { rate.clamp(0.05, 10.0) } else { 1.0 };
    let od = normalize_od(od);
    let capped_goal = goal.min(0.9975);
    let mania_notes: Vec<ManiaNote> = clean
        .iter()
        .map(|n| {
            let hold = n.is_hold != 0 && n.tail_ms > n.head_ms;
            ManiaNote {
                column: n.col,
                time: n.head_ms,
                end_time: if hold { n.tail_ms } else { n.head_ms },
                is_hold: hold,
            }
        })
        .collect();
    let opts = PrismOptions { rate: Some(eff_rate), od: Some(od), goal: Some(capped_goal), overall_only: false };
    let pr = analyze_prism(&mania_notes, key_count, od, &opts)?;
    let base_vals: Vec<(String, f64)> = pr.values.iter().map(|&(k, v)| (k.to_string(), v)).collect();
    let ln_map = LnMap { notes: &mania_notes, key_count, od };
    let disp_vals = match analyze_ln_ssr(&ln_map, eff_rate, Some(od), capped_goal) {
        Some(sk) => ln_skill_display_values(&sk, &base_vals),
        None => base_vals,
    };
    Some(pack_prism_row(&pr, &disp_vals))
}

fn estimate_dan_inner(key_count: i32, notes: &[MkcNoteEvent], rate: f64, od: f64) -> MkcDanResult {
    let mut out = empty_dan_result();
    out.category = copy_cstr("RC");
    if !matches!(key_count, 4 | 6 | 7 | 10) {
        return out;
    }
    let Some(clean) = sanitize_ffi_notes(key_count, notes) else {
        return out;
    };
    out.ln_ratio = notes_ln_ratio(&clean);
    if clean.len() < 2 {
        return out;
    }
    let eff_rate = if rate.is_finite() && rate > 0.0 { rate.clamp(0.05, 10.0) } else { 1.0 };
    let od = normalize_od(od);
    let osu_text = notes_to_osu_text(key_count, &clean, od);
    let parsed = OsuFileParser::parse(&osu_text);
    if key_count == 7 {
        if let Some(pol) = polaris::estimate_polaris_7k(&osu_text, &parsed, eff_rate, OdFlag::Value(od), false) {
            out.valid = 1;
            out.ln_ratio = finite_or_zero(pol.ln_ratio);
            out.sunny_sr = finite_or_zero(pol.sunny_sr);
            out.ln_sr = finite_or_zero(pol.ln_sr);
            out.show_ln = if pol.show_ln { 1 } else { 0 };
            out.category = copy_cstr(classify_category(out.ln_ratio, pol.type_breakdown));
            out.regular_dan = pack_dan_half(&format_from_band_label(7, false, &pol.rc.label, pol.rc.level));
            if let Some(ln) = &pol.ln {
                out.ln_dan = pack_dan_half(&format_from_band_label(7, true, &ln.label, ln.level));
            }
        }
        return out;
    }
    estimate_dan_non_7k(key_count, &osu_text, &parsed, eff_rate, od, out)
}

fn estimate_dan_non_7k(
    key_count: i32,
    osu_text: &str,
    parsed: &OsuFileParser,
    eff_rate: f64,
    od: f64,
    mut out: MkcDanResult,
) -> MkcDanResult {
    let sunny = calculate_sunny(parsed, eff_rate, OdFlag::Value(od), None).ok();
    let sw = calculate_sunny_window(parsed, osu_text, eff_rate, OdFlag::Value(od), None, true).ok();
    if let Some(s) = sunny {
        out.sunny_sr = finite_or_zero(s.star);
        out.ln_ratio = finite_or_zero(s.ln_ratio);
    }
    let raw_ln_star = sw.as_ref().map_or(0.0, |w| if w.no_ln { 0.0 } else { finite_or_zero(w.star) });
    let tb = sw.as_ref().and_then(|w| w.type_breakdown);
    if out.ln_ratio > 0.15 || (raw_ln_star > 1.5 && raw_ln_star > out.sunny_sr * 0.7) {
        out.ln_sr = raw_ln_star;
    }
    out.category = copy_cstr(classify_category(out.ln_ratio, tb));
    // OverallDifficulty is already embedded in osu_text; passing od: None keeps
    // Mixed v3.0 (Azusa, XDC1, and |xdc1 - roxy| >= 0.50 override) enabled.
    let opts = dan_calc::Options {
        rate: eff_rate,
        od: None,
        vibro_adjusted: false,
        star_rating: None,
    };
    if let Ok(est) = dan_calc::estimate(osu_text, &opts) {
        if est.supported {
            if let Some(rc) = &est.rice {
                out.regular_dan = pack_dan_half(&format_from_dan_calc(key_count, false, &rc.label, rc.variant, rc.raw_dan));
            }
            if let Some(ln) = &est.ln {
                out.ln_dan = pack_dan_half(&format_from_dan_calc(key_count, true, &ln.label, ln.variant, ln.raw_dan));
            }
            let primary_ln = est.primary.as_ref().is_some_and(|p| p.family == dan_calc::Family::Ln);
            out.show_ln = if out.ln_dan.has_value != 0 && (est.hybrid || primary_ln || out.ln_ratio >= 0.15) { 1 } else { 0 };
            out.valid = if out.regular_dan.has_value != 0 || out.ln_dan.has_value != 0 { 1 } else { 0 };
            return out;
        }
    }
    if let (Some(s), Some(tables)) = (sunny, leoblack_estimators::intervals::dan_index(key_count as f64)) {
        if let Some((label, level)) = polaris::eval_interval_table(tables.rc_default, s.star) {
            out.regular_dan = pack_dan_half(&format_from_band_label(key_count, false, &label, level));
            out.valid = if out.regular_dan.has_value != 0 { 1 } else { 0 };
        }
    }
    out
}

pub const MKC_CALC_VERSION: i32 = 2;
pub const MKC_STATUS_UNSUPPORTED: i32 = -1;
pub const MKC_STATUS_ERROR: i32 = 0;
pub const MKC_STATUS_VALID: i32 = 1;

#[no_mangle]
pub extern "C" fn mkc_calc_version() -> i32 {
    MKC_CALC_VERSION
}

#[no_mangle]
pub unsafe extern "C" fn mkc_eval_ssr(
    key_count: i32,
    notes_ptr: *const MkcNoteEvent,
    notes_len: usize,
    rate: f64,
    od: f64,
    goal: f64,
    out: *mut MkcRateRow,
) -> i32 {
    if out.is_null() {
        return MKC_STATUS_ERROR;
    }
    *out = MkcRateRow::default();
    if notes_len > 0 && notes_ptr.is_null() {
        return MKC_STATUS_ERROR;
    }
    if !is_prism_key_count(key_count) {
        return MKC_STATUS_UNSUPPORTED;
    }
    if !goal.is_finite() || goal <= 0.80 {
        return MKC_STATUS_VALID;
    }
    let notes = if notes_len == 0 { &[] } else { slice::from_raw_parts(notes_ptr, notes_len) };
    let res = catch_unwind(AssertUnwindSafe(|| eval_ssr_inner(key_count, notes, rate, od, goal)));
    match res {
        Ok(Some(row)) => {
            *out = row;
            MKC_STATUS_VALID
        }
        Ok(None) => MKC_STATUS_UNSUPPORTED,
        Err(_) => MKC_STATUS_ERROR,
    }
}

#[no_mangle]
pub unsafe extern "C" fn mkc_sweep_14_rates(
    key_count: i32,
    notes_ptr: *const MkcNoteEvent,
    notes_len: usize,
    od: f64,
    out: *mut MkcSweep14Result,
) -> i32 {
    if out.is_null() {
        return MKC_STATUS_ERROR;
    }
    *out = empty_sweep_result();
    if notes_len > 0 && notes_ptr.is_null() {
        return MKC_STATUS_ERROR;
    }
    let notes = if notes_len == 0 { &[] } else { slice::from_raw_parts(notes_ptr, notes_len) };
    let res = catch_unwind(AssertUnwindSafe(|| sweep_14_rates_inner(key_count, notes, od)));
    match res {
        Ok(val) => {
            *out = val;
            if val.valid != 0 { MKC_STATUS_VALID } else { MKC_STATUS_UNSUPPORTED }
        }
        Err(_) => MKC_STATUS_ERROR,
    }
}

#[no_mangle]
pub unsafe extern "C" fn mkc_estimate_dan(
    key_count: i32,
    notes_ptr: *const MkcNoteEvent,
    notes_len: usize,
    rate: f64,
    od: f64,
    out: *mut MkcDanResult,
) -> i32 {
    if out.is_null() {
        return MKC_STATUS_ERROR;
    }
    *out = empty_dan_result();
    if notes_len > 0 && notes_ptr.is_null() {
        return MKC_STATUS_ERROR;
    }
    let notes = if notes_len == 0 { &[] } else { slice::from_raw_parts(notes_ptr, notes_len) };
    let res = catch_unwind(AssertUnwindSafe(|| estimate_dan_inner(key_count, notes, rate, od)));
    match res {
        Ok(val) => {
            *out = val;
            if val.valid != 0 { MKC_STATUS_VALID } else { MKC_STATUS_UNSUPPORTED }
        }
        Err(_) => MKC_STATUS_ERROR,
    }
}

#[no_mangle]
pub unsafe extern "C" fn mkc_eval_proj7k_single(
    notes_ptr: *const MkcNoteEvent,
    notes_len: usize,
    rate: f64,
    out: *mut MkcProj7kSingle,
) -> i32 {
    if out.is_null() {
        return 0;
    }
    *out = MkcProj7kSingle {
        valid: 0,
        thumb_right: 0,
        total_d: 0.0,
        total_stars: 0.0,
        level: 0.0,
        skill_stars: [0.0; 8],
    };
    if (notes_len > 0 && notes_ptr.is_null()) || !rate.is_finite() || !(0.05..=10.0).contains(&rate) {
        return 0;
    }
    let notes = if notes_len == 0 { &[] } else { slice::from_raw_parts(notes_ptr, notes_len) };
    let res = catch_unwind(AssertUnwindSafe(|| {
        let clean = sanitize_ffi_notes(7, notes)?;
        let scaled: Vec<(usize, f64, Option<f64>)> = clean
            .iter()
            .map(|n| {
                let tail = if n.is_hold != 0 && n.tail_ms > n.head_ms {
                    Some(n.tail_ms / rate / 1000.0)
                } else {
                    None
                };
                (n.col as usize, n.head_ms / rate / 1000.0, tail)
            })
            .collect();
        proj7k::evaluate_notes(&scaled)
    }));
    if let Ok(Some(p)) = res {
        let mut skill_stars = [0.0f64; 8];
        for k in 0..8 {
            skill_stars[k] = finite_or_zero(p.skill_stars[k]);
        }
        *out = MkcProj7kSingle {
            valid: 1,
            thumb_right: if p.thumb_right { 1 } else { 0 },
            total_d: finite_or_zero(p.total_d),
            total_stars: finite_or_zero(p.total_stars),
            level: finite_or_zero(proj7k::proj7k_star_to_level(p.total_stars)),
            skill_stars,
        };
        1
    } else {
        0
    }
}

#[no_mangle]
pub unsafe extern "C" fn mkc_eval_polaris_osu(
    osu_ptr: *const u8,
    osu_len: usize,
    rate: f64,
    od: f64,
    out: *mut MkcPolarisOsuResult,
) -> i32 {
    if out.is_null() {
        return 0;
    }
    *out = MkcPolarisOsuResult {
        valid: 0,
        show_ln: 0,
        sunny_sr: 0.0,
        ln_sr: 0.0,
        ln_ratio: 0.0,
        rc_level: 0.0,
        ln_level: 0.0,
        rc_in_range: 0,
        ln_in_range: 0,
        est_diff: [0; 96],
    };
    if osu_ptr.is_null() {
        return 0;
    }
    let bytes = slice::from_raw_parts(osu_ptr, osu_len);
    let Ok(osu_text) = std::str::from_utf8(bytes) else {
        return 0;
    };
    let eff_rate = if rate.is_finite() && rate > 0.0 { rate.clamp(0.05, 10.0) } else { 1.0 };
    let res = catch_unwind(AssertUnwindSafe(|| {
        let parsed = OsuFileParser::parse(osu_text);
        let od_flag = if od.is_finite() && od >= 0.0 {
            OdFlag::Value(od.clamp(0.0, 20.0))
        } else {
            OdFlag::Chart
        };
        polaris::estimate_polaris_7k(osu_text, &parsed, eff_rate, od_flag, false)
    }));
    if let Ok(Some(pol)) = res {
        *out = MkcPolarisOsuResult {
            valid: 1,
            show_ln: if pol.show_ln { 1 } else { 0 },
            sunny_sr: finite_or_zero(pol.sunny_sr),
            ln_sr: finite_or_zero(pol.ln_sr),
            ln_ratio: finite_or_zero(pol.ln_ratio),
            rc_level: finite_or_zero(pol.rc.level),
            ln_level: pol.ln.as_ref().map_or(0.0, |h| finite_or_zero(h.level)),
            rc_in_range: if pol.rc.in_range { 1 } else { 0 },
            ln_in_range: pol.ln.as_ref().map_or(0, |h| if h.in_range { 1 } else { 0 }),
            est_diff: copy_cstr(&pol.est_diff),
        };
        1
    } else {
        0
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ptr;

    #[test]
    fn calc_version_is_two() {
        assert_eq!(mkc_calc_version(), 2);
    }

    #[test]
    fn eval_ssr_prism_contracts_and_goal_bounds() {
        let notes7: Vec<MkcNoteEvent> = (0..160)
            .map(|i| MkcNoteEvent {
                col: (i % 7) as i32,
                head_ms: (i as f64) * 110.0,
                tail_ms: (i as f64) * 110.0 + if i % 4 == 0 { 90.0 } else { 0.0 },
                is_hold: if i % 4 == 0 { 1 } else { 0 },
            })
            .collect();
        let mut row = MkcRateRow::default();
        let mut row_cap = MkcRateRow::default();
        let mut row_over = MkcRateRow::default();
        let mut sw = empty_sweep_result();
        unsafe {
            assert_eq!(mkc_eval_ssr(7, ptr::null(), 1, 1.0, 8.0, 0.95, &mut row), MKC_STATUS_ERROR);
            assert_eq!(mkc_eval_ssr(7, notes7.as_ptr(), notes7.len(), 1.0, 8.0, 0.95, ptr::null_mut()), MKC_STATUS_ERROR);
            assert_eq!(mkc_eval_ssr(4, notes7.as_ptr(), notes7.len(), 1.0, 8.0, 0.95, &mut row), MKC_STATUS_UNSUPPORTED);
            assert_eq!(mkc_eval_ssr(5, notes7.as_ptr(), notes7.len(), 1.0, 8.0, 0.95, &mut row), MKC_STATUS_UNSUPPORTED);

            for low_goal in [f64::NAN, -1.0, 0.0, 0.79, 0.80] {
                row.overall = 42.0;
                row.axes = [9.0; 8];
                assert_eq!(mkc_eval_ssr(7, notes7.as_ptr(), notes7.len(), 1.0, 8.0, low_goal, &mut row), MKC_STATUS_VALID);
                assert_eq!(row.overall, 0.0);
                assert_eq!(row.axes, [0.0; 8]);
            }

            assert_eq!(mkc_eval_ssr(7, notes7.as_ptr(), notes7.len(), 1.0, 8.0, 0.93, &mut row), MKC_STATUS_VALID);
            assert!(row.overall > 0.0);
            assert_eq!(row.axes[2], row.axes[7]);

            assert_eq!(mkc_eval_ssr(7, notes7.as_ptr(), notes7.len(), 1.0, 8.0, 0.9975, &mut row_cap), MKC_STATUS_VALID);
            assert_eq!(mkc_eval_ssr(7, notes7.as_ptr(), notes7.len(), 1.0, 8.0, 1.0, &mut row_over), MKC_STATUS_VALID);
            assert_eq!(row_cap.overall, row_over.overall);
            assert_eq!(row_cap.axes, row_over.axes);
            assert!(row_cap.overall >= row.overall);

            // 7K sweep uses Prism (axes[2] == axes[7] merged Chordjack -> Jack).
            assert_eq!(mkc_sweep_14_rates(7, notes7.as_ptr(), notes7.len(), 8.0, &mut sw), MKC_STATUS_VALID);
            assert_eq!(sw.rates[3].axes[2], sw.rates[3].axes[7]);
        }
    }

    #[test]
    fn sweep_distinguishes_error_unsupported_valid() {
        let mut sw = empty_sweep_result();
        let dummy = MkcNoteEvent { col: 0, head_ms: 100.0, tail_ms: 100.0, is_hold: 0 };
        unsafe {
            assert_eq!(mkc_sweep_14_rates(7, ptr::null(), 1, 8.0, &mut sw), MKC_STATUS_ERROR);
            assert_eq!(mkc_sweep_14_rates(7, &dummy, 1, 8.0, ptr::null_mut()), MKC_STATUS_ERROR);

            // Empty / unsupported key count charts return UNSUPPORTED (-1).
            assert_eq!(mkc_sweep_14_rates(7, ptr::null(), 0, 8.0, &mut sw), MKC_STATUS_UNSUPPORTED);
            assert_eq!(mkc_sweep_14_rates(5, &dummy, 1, 8.0, &mut sw), MKC_STATUS_UNSUPPORTED);

            // Synthetic dense 7K and 8K charts return VALID (1).
            let notes7: Vec<MkcNoteEvent> = (0..120)
                .map(|i| MkcNoteEvent {
                    col: (i % 7) as i32,
                    head_ms: (i as f64) * 125.0,
                    tail_ms: (i as f64) * 125.0,
                    is_hold: 0,
                })
                .collect();
            assert_eq!(mkc_sweep_14_rates(7, notes7.as_ptr(), notes7.len(), 8.0, &mut sw), MKC_STATUS_VALID);
            assert_eq!(sw.valid, 1);

            let notes8: Vec<MkcNoteEvent> = (0..120)
                .map(|i| MkcNoteEvent {
                    col: (i % 8) as i32,
                    head_ms: (i as f64) * 125.0,
                    tail_ms: (i as f64) * 125.0,
                    is_hold: 0,
                })
                .collect();
            assert_eq!(mkc_sweep_14_rates(8, notes8.as_ptr(), notes8.len(), 8.0, &mut sw), MKC_STATUS_VALID);
            assert_eq!(sw.valid, 1);
        }
    }

    #[test]
    fn ffi_bounded_property_fuzz_1000_no_panic_and_status_codes() {
        let mut sw = empty_sweep_result();
        let mut p7 = MkcProj7kSingle { valid: 0, thumb_right: 0, total_d: 0.0, total_stars: 0.0, level: 0.0, skill_stars: [0.0; 8] };
        let mut pol = MkcPolarisOsuResult {
            valid: 0, show_ln: 0, sunny_sr: 0.0, ln_sr: 0.0, ln_ratio: 0.0,
            rc_level: 0.0, ln_level: 0.0, rc_in_range: 0, ln_in_range: 0, est_diff: [0; 96],
        };
        let one = MkcNoteEvent { col: 0, head_ms: 100.0, tail_ms: 100.0, is_hold: 0 };
        unsafe {
            assert_eq!(mkc_sweep_14_rates(7, ptr::null(), 1, 8.0, &mut sw), MKC_STATUS_ERROR);
            assert_eq!(mkc_sweep_14_rates(7, &one, 1, 8.0, ptr::null_mut()), MKC_STATUS_ERROR);
            assert_eq!(mkc_sweep_14_rates(7, ptr::null(), 0, 8.0, &mut sw), MKC_STATUS_UNSUPPORTED);
            assert_eq!(mkc_eval_proj7k_single(ptr::null(), 1, 1.0, &mut p7), 0);
            assert_eq!(mkc_eval_polaris_osu(ptr::null(), 4, 1.0, 8.0, &mut pol), 0);
            for k in [0, 1, 2, 3, 4, 5, 9, 10, 99] {
                assert_eq!(mkc_sweep_14_rates(k, &one, 1, 8.0, &mut sw), MKC_STATUS_UNSUPPORTED);
            }
            for k in [6, 7, 8] {
                for ln in [0u8, 1u8] {
                    let chart: Vec<MkcNoteEvent> = (0..120)
                        .map(|i| MkcNoteEvent {
                            col: (i % k as usize) as i32,
                            head_ms: (i as f64) * 120.0,
                            tail_ms: (i as f64) * 120.0 + if ln != 0 && i % 2 == 0 { 80.0 } else { 0.0 },
                            is_hold: if ln != 0 && i % 2 == 0 { 1 } else { 0 },
                        })
                        .collect();
                    assert_eq!(mkc_sweep_14_rates(k, chart.as_ptr(), chart.len(), 8.0, &mut sw), MKC_STATUS_VALID);
                    assert_eq!(sw.valid, 1);
                }
            }
        }
        let mut seed: u64 = 0x9E37_79B9_7F4A_7C15;
        let mut next_u64 = || {
            seed ^= seed << 13;
            seed ^= seed >> 7;
            seed ^= seed << 17;
            seed
        };
        let weird_ms = [f64::NAN, f64::INFINITY, f64::NEG_INFINITY, -500.0, -0.0, 0.0, 120.0, 2.5e8];
        let rates = [0.0, -1.0, 1.0, 100.0, f64::NAN, f64::INFINITY];
        let keys = [-1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 99];
        for _ in 0..1000 {
            let k = keys[(next_u64() as usize) % keys.len()];
            let n = (next_u64() as usize) % 24;
            let notes: Vec<MkcNoteEvent> = (0..n)
                .map(|i| {
                    let h = if next_u64() % 4 == 0 { weird_ms[(next_u64() as usize) % weird_ms.len()] } else { (i as f64) * 90.0 - 150.0 };
                    let t = if next_u64() % 4 == 0 { weird_ms[(next_u64() as usize) % weird_ms.len()] } else { h + 60.0 };
                    MkcNoteEvent { col: ((next_u64() % 12) as i32) - 2, head_ms: h, tail_ms: t, is_hold: (next_u64() & 1) as u8 }
                })
                .collect();
            let rate = rates[(next_u64() as usize) % rates.len()];
            let od = rates[(next_u64() as usize) % rates.len()];
            unsafe {
                let ptr = if notes.is_empty() { ptr::null() } else { notes.as_ptr() };
                let r1 = mkc_sweep_14_rates(k, ptr, notes.len(), od, &mut sw);
                assert!(matches!(r1, MKC_STATUS_UNSUPPORTED | MKC_STATUS_ERROR | MKC_STATUS_VALID));
                let r2 = mkc_eval_proj7k_single(ptr, notes.len(), rate, &mut p7);
                assert!(r2 == 0 || r2 == 1);
            }
        }
    }
}
