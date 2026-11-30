use std::borrow::Cow;

use crate::sunny::{compute_sunny_sr, resolve_od, Note};
use crate::{OdFlag, OsuFileParser, ParseStatus, ReworkError};
use jsmath::to_int32;

const MIN_LN_DENSITY: f64 = 0.20;
const TYPELN_MIN_LN_DENSITY: f64 = 1.00;
const SV_FIXED_BLOCK_MS: f64 = 5000.0;
const SV_EPS: f64 = 0.05;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct TypeBreakdown {
    pub all: usize,
    pub rc: usize,
    pub mix: usize,
    pub hb: usize,
    pub ln: usize,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct SunnyWindowStar {
    pub star: f64,
    pub ln_ratio: f64,
    pub column_count: f64,
    pub ln_parts_ratio: f64,
    pub no_ln: bool,
    pub type_breakdown: Option<TypeBreakdown>,
}

#[derive(Clone, Copy)]
struct TimingPoint {
    offset: f64,
    beat_length: f64,
    signature: i32,
}

fn parse_timings_and_detect_sv(osu_text: &str) -> (Vec<TimingPoint>, bool) {
    let mut in_timing = false;
    let mut uninherited: Vec<TimingPoint> = Vec::new();
    let mut sv_total_ms = 0.0f64;
    let mut sv_intervals = 0usize;
    let mut in_sv = false;
    let mut sv_start_time = 0.0f64;

    for line in osu_text.split('\n') {
        let t = line.trim();
        if t == "[TimingPoints]" {
            in_timing = true;
            continue;
        }
        if in_timing && t.starts_with('[') {
            break;
        }
        if !in_timing || t.starts_with("//") || t.is_empty() {
            continue;
        }
        let mut parts = t.split(',');
        let offset = parts.next().and_then(|s| s.trim().parse::<f64>().ok()).unwrap_or(f64::NAN);
        let beat_length = parts.next().and_then(|s| s.trim().parse::<f64>().ok()).unwrap_or(f64::NAN);
        let sig_raw = parts.next().and_then(|s| s.trim().parse::<i32>().ok()).unwrap_or(0);
        let signature = if sig_raw == 0 { 4 } else { sig_raw };

        if beat_length > 0.0 {
            uninherited.push(TimingPoint { offset, beat_length, signature });
        } else {
            let vel = -100.0 / beat_length;
            let is_non_one = (vel - 1.0).abs() > SV_EPS;
            if is_non_one && !in_sv {
                sv_intervals += 1;
                in_sv = true;
                sv_start_time = offset;
            } else if !is_non_one && in_sv {
                sv_total_ms += offset - sv_start_time;
                in_sv = false;
            }
        }
    }
    if in_sv {
        let last_off = uninherited.last().map_or(0.0, |tp| tp.offset);
        sv_total_ms += last_off - sv_start_time;
    }
    let timings = if uninherited.is_empty() {
        vec![TimingPoint { offset: 0.0, beat_length: 500.0, signature: 4 }]
    } else {
        uninherited
    };
    let is_sv = sv_intervals > 1 && sv_total_ms > 2000.0;
    (timings, is_sv)
}

fn get_unit_length(timings: &[TimingPoint], time_ms: f64) -> f64 {
    let mut active = timings[0];
    for &tp in timings {
        if tp.offset <= time_ms {
            active = tp;
        } else {
            break;
        }
    }
    active.signature as f64 * active.beat_length * 4.0
}

fn compute_ln_duration(p: &OsuFileParser, time_end: f64, note_start_idx: usize, note_end_idx: usize) -> f64 {
    let mut merged = 0.0f64;
    let mut cur_start = -1e300f64;
    let mut cur_end = -1e300f64;
    for k in note_start_idx..=note_end_idx {
        if p.note_starts[k] >= time_end {
            break;
        }
        if (to_int32(p.note_types[k]) & 128) != 0 {
            if cur_start != -1e300 && p.note_starts[k] > cur_end {
                merged += cur_end - cur_start;
                cur_start = -1e300;
                cur_end = -1e300;
            }
            if cur_start == -1e300 {
                cur_start = p.note_starts[k];
                cur_end = p.note_ends[k];
            } else {
                cur_end = jsmath::max(cur_end, p.note_ends[k]);
            }
        }
    }
    if cur_start != -1e300 {
        merged += cur_end - cur_start;
    }
    merged
}

struct BlockRange {
    rice_count: usize,
    ln_count: usize,
    note_start_idx: Option<usize>,
    note_end_idx: usize,
    next_index: usize,
}

fn count_notes_in_range(p: &OsuFileParser, time_start: f64, time_end: f64, start_index: usize) -> BlockRange {
    let mut rc = 0usize;
    let mut ln = 0usize;
    let mut note_start_idx = None;
    let mut note_end_idx = 0usize;
    let mut idx = start_index;
    let len = p.columns.len();
    while idx < len && p.note_starts[idx] < time_end {
        if p.note_starts[idx] >= time_start {
            if (to_int32(p.note_types[idx]) & 128) == 0 {
                rc += 1;
            } else {
                ln += 1;
            }
            if note_start_idx.is_none() {
                note_start_idx = Some(idx);
            }
            note_end_idx = idx;
        }
        idx += 1;
    }
    BlockRange { rice_count: rc, ln_count: ln, note_start_idx, note_end_idx, next_index: idx }
}

fn is_ln_percentage_valid(rc: usize, ln: usize, min_ln_density: f64) -> bool {
    let total = rc + ln;
    total > 0 && (ln as f64 / total as f64) >= min_ln_density
}

fn is_ln_duration_valid(p: &OsuFileParser, note_start_idx: Option<usize>, note_end_idx: usize, block_start: f64, block_end: f64, threshold: f64) -> bool {
    let Some(start_idx) = note_start_idx else {
        return false;
    };
    let duration = compute_ln_duration(p, block_end, start_idx, note_end_idx);
    duration / (block_end - block_start) > threshold
}

fn get_ln_parts(pure_ln: bool, p: &OsuFileParser, osu_text: &str, speed_rate: f64) -> Vec<(usize, usize)> {
    let min_ln_density = if pure_ln { TYPELN_MIN_LN_DENSITY } else { MIN_LN_DENSITY };
    if p.status == ParseStatus::Fail || p.status == ParseStatus::NotMania || p.get_ln_ratio() <= 0.0 || p.columns.is_empty() {
        return Vec::new();
    }
    let sr = if speed_rate != 0.0 { speed_rate } else { 1.0 };
    let (tp_timings, is_sv) = parse_timings_and_detect_sv(osu_text);
    let get_block_len = |time_ms: f64| -> f64 {
        if is_sv {
            SV_FIXED_BLOCK_MS * sr
        } else {
            get_unit_length(&tp_timings, time_ms) * sr
        }
    };

    let first_note_time = p.note_starts[0];
    let last_note_time = p.note_starts[p.columns.len() - 1];
    let mut block_start = first_note_time;
    let mut window_list1: Vec<(usize, usize)> = Vec::new();
    let mut scan_index = 0usize;

    while block_start <= last_note_time {
        let block_len = get_block_len(block_start);
        let block_end = block_start + block_len;
        if !(block_len > 0.0) || !(block_end > block_start) {
            break;
        }
        let block = count_notes_in_range(p, block_start, block_end, scan_index);
        scan_index = block.next_index;
        let Some(b_start_idx) = block.note_start_idx else {
            block_start = block_end;
            continue;
        };
        if is_ln_percentage_valid(block.rice_count, block.ln_count, min_ln_density) {
            let mut extend_end = block_end;
            let mut extend_note_end = block.note_end_idx;
            let mut accum_rc = block.rice_count;
            let mut accum_ln = block.ln_count;
            loop {
                let next_start = extend_end;
                let next_len = get_block_len(next_start);
                let next_end = next_start + next_len;
                if !(next_len > 0.0) || !(next_end > next_start) {
                    break;
                }
                let peek = count_notes_in_range(p, next_start, next_end, scan_index);
                if peek.note_start_idx.is_none() {
                    break;
                }
                if !is_ln_duration_valid(p, peek.note_start_idx, peek.note_end_idx, next_start, next_end, 0.25) {
                    break;
                }
                if !is_ln_percentage_valid(accum_rc + peek.rice_count, accum_ln + peek.ln_count, min_ln_density) {
                    break;
                }
                extend_end = next_end;
                extend_note_end = peek.note_end_idx;
                accum_rc += peek.rice_count;
                accum_ln += peek.ln_count;
                scan_index = peek.next_index;
            }
            window_list1.push((b_start_idx, extend_note_end));
            block_start = extend_end;
        } else {
            let next_start = block_end;
            let next_end = next_start + get_block_len(next_start);
            let peek = count_notes_in_range(p, next_start, next_end, scan_index);
            if peek.note_start_idx.is_some()
                && !pure_ln
                && is_ln_duration_valid(p, peek.note_start_idx, peek.note_end_idx, next_start, next_end, 0.25)
            {
                window_list1.push((b_start_idx, peek.note_end_idx));
            }
            scan_index = peek.next_index;
            block_start = next_end;
        }
    }
    merge_window_ranges(&window_list1)
}

fn merge_window_ranges(list1: &[(usize, usize)]) -> Vec<(usize, usize)> {
    if list1.is_empty() {
        return Vec::new();
    }
    let mut out = Vec::new();
    let mut cur_start = list1[0].0;
    let mut cur_end = list1[0].1;
    for &(s, e) in &list1[1..] {
        if s <= cur_end + 1 {
            cur_end = e;
        } else {
            out.push((cur_start, cur_end));
            cur_start = s;
            cur_end = e;
        }
    }
    out.push((cur_start, cur_end));
    out
}

fn get_cutted_note_seq(temp: &[(f64, f64, f64)]) -> Vec<(f64, f64, f64)> {
    let mut current_time: Option<f64> = None;
    let mut ln_start = -1e300f64;
    let mut ln_end = -1e300f64;
    let mut ranges: Vec<(f64, f64)> = Vec::new();
    for &(_, start, end) in temp {
        if current_time != Some(start) {
            if ln_start != -1e300 && ln_end < start {
                ranges.push((ln_start, ln_end));
                ln_start = -1e300;
                ln_end = -1e300;
            }
            current_time = Some(start);
        }
        if end != -1.0 {
            if ln_start == -1e300 {
                ln_start = start;
            }
            ln_end = jsmath::max(ln_end, end);
        }
    }
    if ln_start != -1e300 {
        ranges.push((ln_start, ln_end));
    }
    if ranges.is_empty() {
        return Vec::new();
    }
    let mut i = 0usize;
    let mut out = Vec::new();
    for &(k, start, end) in temp {
        if start > ranges[i].1 {
            i += 1;
        }
        if i >= ranges.len() {
            break;
        }
        if start >= ranges[i].0 {
            out.push((k, start, end));
        }
    }
    out
}

fn collect_scaled_notes(p: &OsuFileParser, indices: &[(usize, usize)], time_scale: f64) -> Vec<(f64, f64, f64)> {
    let mut out = Vec::new();
    for &(s, e) in indices {
        for i in s..=e {
            let k = p.columns[i];
            let h = (p.note_starts[i] * time_scale).floor();
            let t = if (to_int32(p.note_types[i]) & 128) != 0 {
                let raw_t = p.note_ends[i];
                if raw_t >= 0.0 { (raw_t * time_scale).floor() } else { raw_t }
            } else {
                -1.0
            };
            out.push((k, h, t));
        }
    }
    out
}

fn get_type_breakdown(p: &OsuFileParser, hb_len: usize, osu_text: &str, speed_rate: f64, time_scale: f64) -> TypeBreakdown {
    let all = p.columns.len();
    let mix_len = if all > 0 {
        let all_scaled = collect_scaled_notes(p, &[(0, all - 1)], time_scale);
        get_cutted_note_seq(&all_scaled).len()
    } else {
        0
    };
    let ln_parts = get_ln_parts(true, p, osu_text, speed_rate);
    let ln_scaled = collect_scaled_notes(p, &ln_parts, time_scale);
    let ln_len = get_cutted_note_seq(&ln_scaled).len();
    TypeBreakdown {
        all,
        rc: all.saturating_sub(mix_len),
        mix: mix_len.saturating_sub(hb_len),
        hb: hb_len.saturating_sub(ln_len),
        ln: ln_len,
    }
}

pub fn calculate_sunny_window(
    chart: &OsuFileParser,
    osu_text: &str,
    speed_rate: f64,
    od_flag: OdFlag,
    cvt_flag: Option<&str>,
    enable_analyze_ln: bool,
) -> Result<SunnyWindowStar, ReworkError> {
    let needs_in = cvt_flag.is_some_and(|c| !c.is_empty() && c.contains("IN"));
    let needs_ho = cvt_flag.is_some_and(|c| !c.is_empty() && c.contains("HO"));
    let p: Cow<OsuFileParser> = if needs_in || needs_ho {
        let mut c = chart.clone();
        if needs_in { c.mod_in(); }
        if needs_ho { c.mod_ho(); }
        Cow::Owned(c)
    } else {
        Cow::Borrowed(chart)
    };
    let ln_ratio = p.get_ln_ratio();
    let column_count = p.get_column_count();
    match p.status {
        ParseStatus::Fail => return Err(ReworkError::ParseFailed),
        ParseStatus::NotMania => return Err(ReworkError::NotMania),
        ParseStatus::Ok | ParseStatus::Init => {}
    }
    if ln_ratio <= 0.0 {
        let tb = enable_analyze_ln.then_some(TypeBreakdown { all: p.columns.len(), rc: p.columns.len(), mix: 0, hb: 0, ln: 0 });
        return Ok(SunnyWindowStar { star: 0.0, ln_ratio, column_count, ln_parts_ratio: 0.0, no_ln: true, type_breakdown: tb });
    }
    let od = resolve_od(p.od, od_flag);
    let time_scale = if speed_rate != 0.0 { 1.0 / speed_rate } else { 1.0 };
    let ln_parts = get_ln_parts(false, &p, osu_text, speed_rate);
    if ln_parts.is_empty() {
        let tb = enable_analyze_ln.then(|| get_type_breakdown(&p, 0, osu_text, speed_rate, time_scale));
        return Ok(SunnyWindowStar { star: 0.0, ln_ratio, column_count, ln_parts_ratio: 0.0, no_ln: true, type_breakdown: tb });
    }
    let temp = collect_scaled_notes(&p, &ln_parts, time_scale);
    let mut raw = get_cutted_note_seq(&temp);
    let tb = enable_analyze_ln.then(|| get_type_breakdown(&p, raw.len(), osu_text, speed_rate, time_scale));
    if raw.is_empty() || column_count <= 0.0 {
        return Ok(SunnyWindowStar { star: 0.0, ln_ratio, column_count, ln_parts_ratio: 0.0, no_ln: true, type_breakdown: tb });
    }
    let ln_parts_ratio = raw.len() as f64 / p.columns.len() as f64;
    let mut x = 0.3 * jsmath::sqrt((64.5 - (od * 3.0).ceil()) / 500.0);
    x = jsmath::min(x, 0.6 * (x - 0.09) + 0.09);
    raw.sort_by(|a, b| {
        if a.1 != b.1 { a.1.partial_cmp(&b.1).unwrap() } else { a.0.partial_cmp(&b.0).unwrap() }
    });
    let kk = column_count as usize;
    let note_seq: Vec<Note> = raw
        .into_iter()
        .filter(|&(k, _, _)| k >= 0.0 && k < column_count)
        .map(|(k, h, t)| Note { k: k as usize, h, t })
        .collect();
    if note_seq.is_empty() {
        return Ok(SunnyWindowStar { star: 0.0, ln_ratio, column_count, ln_parts_ratio: 0.0, no_ln: true, type_breakdown: tb });
    }
    let sr = compute_sunny_sr(kk, x, &note_seq, false, false);
    Ok(SunnyWindowStar { star: sr, ln_ratio, column_count, ln_parts_ratio, no_ln: false, type_breakdown: tb })
}
