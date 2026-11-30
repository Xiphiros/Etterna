use leoblack_estimators::intervals::{dan_index, IntervalRow};
use leoblack_parser::OsuFileParser;
use leoblack_rework::{calculate_sunny, calculate_sunny_window, OdFlag, TypeBreakdown};

pub const POLARIS_LEVEL_KNOTS: [f64; 29] = [
    -0.75, -0.25, 0.25, 0.75, 1.25, 1.75, 2.25, 2.75, 3.25, 3.75,
    4.25, 4.75, 5.25, 5.75, 6.25, 6.75, 7.25, 7.75, 8.25, 8.75,
    9.25, 9.75, 10.25, 10.75, 11.25, 11.75, 12.25, 12.75, 13.25,
];

const B_RC_FIT: [f64; 29] = [
    -0.376, -0.376, -0.228, 0.003, 0.116, 0.164, 0.252, 0.397, 0.486, 0.36,
    0.143, 0.042, 0.11, 0.209, 0.229, 0.223, 0.238, 0.212, 0.09, -0.033,
    -0.05, 0.012, 0.041, 0.039, 0.032, 0.0, -0.014, -0.036, -0.087,
];

const R_RC_FIT: [f64; 29] = [
    0.022, 0.022, 0.0, 0.0, 0.077, 0.0, 0.0, 0.0, 0.123, 0.441,
    0.567, 0.492, 0.678, 0.945, 0.914, 0.833, 0.926, 1.064, 1.133, 1.166,
    1.098, 0.957, 0.833, 0.729, 0.633, 0.511, 0.42, 0.324, 0.187,
];

const B_LN_FIT: [f64; 29] = [
    -0.054, -0.054, -0.054, -0.054, -0.068, -0.066, -0.051, -0.023, 0.057, 0.044,
    -0.017, 0.053, 0.13, 0.174, 0.118, -0.113, -0.251, -0.228, -0.225, -0.296,
    -0.312, -0.182, -0.043, 0.01, -0.007, -0.084, -0.172, -0.191, -0.165,
];

const R_LN_FIT: [f64; 29] = [
    0.144, 0.144, 0.144, 0.144, 0.144, 0.144, 0.144, 0.144, 0.144, 0.144,
    0.144, 0.144, 0.144, 0.144, 0.144, 0.144, 0.144, 0.144, 0.18, 0.253,
    0.289, 0.289, 0.303, 0.29, 0.277, 0.236, 0.155, 0.241, 0.381,
];

const H_LN: [(f64, f64); 6] = [
    (0.4375, 0.06),
    (0.575, 0.264),
    (0.725, 0.306),
    (0.85, 0.136),
    (0.935, 0.429),
    (0.99, 1.001),
];

pub const POLARIS_MIN_LEVEL_STEP: f64 = 0.05;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PolarisSide {
    Rc,
    Ln,
}

pub fn repair_polaris_curve(fit_b: &[f64; 29], fit_r: &[f64; 29]) -> ([f64; 29], [f64; 29]) {
    let mut r = *fit_r;
    for v in &mut r {
        if *v < 0.0 {
            *v = 0.0;
        }
    }
    let mut b = *fit_b;
    for i in 1..POLARIS_LEVEL_KNOTS.len() {
        let span = POLARIS_LEVEL_KNOTS[i] - POLARIS_LEVEL_KNOTS[i - 1];
        let required = POLARIS_MIN_LEVEL_STEP - span - jsmath::min(0.0, r[i] - r[i - 1]);
        if b[i] - b[i - 1] < required {
            b[i] = b[i - 1] + required;
        }
    }
    (b, r)
}

fn interp_curve(values: &[f64; 29], x: f64) -> f64 {
    let last = POLARIS_LEVEL_KNOTS.len() - 1;
    if x <= POLARIS_LEVEL_KNOTS[0] {
        return values[0];
    }
    if x >= POLARIS_LEVEL_KNOTS[last] {
        return values[last];
    }
    for i in 0..last {
        if x >= POLARIS_LEVEL_KNOTS[i] && x <= POLARIS_LEVEL_KNOTS[i + 1] {
            let t = (x - POLARIS_LEVEL_KNOTS[i]) / (POLARIS_LEVEL_KNOTS[i + 1] - POLARIS_LEVEL_KNOTS[i]);
            return values[i] + (values[i + 1] - values[i]) * t;
        }
    }
    values[last]
}

fn interp_knots(pairs: &[(f64, f64)], x: f64) -> f64 {
    if x <= pairs[0].0 {
        return pairs[0].1;
    }
    let last = pairs.len() - 1;
    if x >= pairs[last].0 {
        return pairs[last].1;
    }
    for i in 0..last {
        let (x0, y0) = pairs[i];
        let (x1, y1) = pairs[i + 1];
        if x >= x0 && x <= x1 {
            let t = if x1 > x0 { (x - x0) / (x1 - x0) } else { 0.0 };
            return y0 + (y1 - y0) * t;
        }
    }
    pairs[last].1
}

pub fn compute_polaris_correction(side: PolarisSide, level: f64, rate: f64, ln_ratio: f64, key_count: i32) -> f64 {
    if !level.is_finite() || !rate.is_finite() || rate < 1.0 || key_count != 7 {
        return 0.0;
    }
    let (b, r) = match side {
        PolarisSide::Rc => repair_polaris_curve(&B_RC_FIT, &R_RC_FIT),
        PolarisSide::Ln => repair_polaris_curve(&B_LN_FIT, &R_LN_FIT),
    };
    let mut corr = interp_curve(&b, level);
    if rate > 1.0 {
        corr += interp_curve(&r, level) * jsmath::min(1.0, (rate - 1.0) / 0.5);
    }
    if side == PolarisSide::Ln {
        corr += interp_knots(&H_LN, ln_ratio);
    }
    corr
}

fn tier_offset(tier: &str) -> f64 {
    match tier {
        "low" => -0.4,
        "mid/low" => -0.2,
        "mid" => 0.0,
        "mid/high" => 0.2,
        "high" => 0.4,
        _ => f64::NAN,
    }
}

struct LevelMap {
    xs: Vec<f64>,
    ys: Vec<f64>,
    s0: f64,
    s1: f64,
    band_levels: Vec<f64>,
    band_labels: Vec<&'static str>,
}

fn build_level_map(table: &[IntervalRow]) -> LevelMap {
    let mut seen: Vec<(String, f64)> = Vec::new();
    let mut xs: Vec<f64> = Vec::new();
    let mut ys: Vec<f64> = Vec::new();
    let mut band_levels = Vec::with_capacity(table.len());
    let mut band_labels = Vec::with_capacity(table.len());
    let mut prev_level: Option<f64> = None;
    for &(lo, hi, label) in table {
        let parts: Vec<&str> = label.split(' ').collect();
        let tier = parts[parts.len() - 1];
        let base = parts[..parts.len() - 1].join(" ");
        let base_level = match seen.iter().find(|(name, _)| *name == base) {
            Some(&(_, lv)) => lv,
            None => {
                let tok = base.split(' ').last().unwrap_or("");
                let numeric = !tok.is_empty() && tok.bytes().all(|c| c.is_ascii_digit());
                let lv = if numeric && !base.starts_with("Wild") {
                    let n = jsmath::js_number_from_str(tok);
                    if base.starts_with("Intro") { n - 3.0 } else { n }
                } else {
                    prev_level.map_or(0.0, |p| p + 1.0)
                };
                seen.push((base, lv));
                prev_level = Some(lv);
                lv
            }
        };
        let value = base_level + tier_offset(tier);
        for (x, y) in [(lo, value - 0.1), (hi, value + 0.1)] {
            if xs.is_empty() || x > xs[xs.len() - 1] {
                xs.push(x);
                ys.push(y);
            }
        }
        band_levels.push(value);
        band_labels.push(label);
    }
    let last = xs.len() - 1;
    let i0 = last.min(10);
    let i1 = last.saturating_sub(10);
    let s0 = if xs[i0] > xs[0] { (ys[i0] - ys[0]) / (xs[i0] - xs[0]) } else { 0.0 };
    let s1 = if xs[last] > xs[i1] { (ys[last] - ys[i1]) / (xs[last] - xs[i1]) } else { 0.0 };
    LevelMap { xs, ys, s0, s1, band_levels, band_labels }
}

fn star_to_level(map: &LevelMap, star: f64) -> f64 {
    let last = map.xs.len() - 1;
    if star <= map.xs[0] {
        return map.ys[0] + (star - map.xs[0]) * map.s0;
    }
    if star >= map.xs[last] {
        return map.ys[last] + (star - map.xs[last]) * map.s1;
    }
    let (mut lo, mut hi) = (0usize, last);
    while hi - lo > 1 {
        let mid = (lo + hi) >> 1;
        if map.xs[mid] <= star { lo = mid; } else { hi = mid; }
    }
    let t = (star - map.xs[lo]) / (map.xs[hi] - map.xs[lo]);
    map.ys[lo] + (map.ys[hi] - map.ys[lo]) * t
}

fn level_to_label(map: &LevelMap, level: f64, star: f64, table: &[IntervalRow]) -> String {
    if star < table[0].0 {
        return format!("< {}", table[0].2);
    }
    if star > table[table.len() - 1].1 {
        return format!("> {}", table[table.len() - 1].2);
    }
    let mut best = 0usize;
    let mut best_dist = f64::INFINITY;
    for (i, &band) in map.band_levels.iter().enumerate() {
        let d = (level - band).abs();
        if d < best_dist {
            best_dist = d;
            best = i;
        }
    }
    map.band_labels[best].to_string()
}

#[derive(Clone, Debug)]
pub struct PolarisHalf {
    pub label: String,
    pub base: f64,
    pub level: f64,
    pub in_range: bool,
}

#[derive(Clone, Debug)]
pub struct PolarisEstimate {
    pub sunny_sr: f64,
    pub ln_sr: f64,
    pub ln_ratio: f64,
    pub show_ln: bool,
    pub rc: PolarisHalf,
    pub ln: Option<PolarisHalf>,
    pub est_diff: String,
    pub type_breakdown: Option<TypeBreakdown>,
}

fn calibrate_half(table: &[IntervalRow], star: f64, rate: f64, ln_ratio: f64, side: PolarisSide) -> PolarisHalf {
    let map = build_level_map(table);
    let base = star_to_level(&map, star);
    let level = base + compute_polaris_correction(side, base, rate, ln_ratio, 7);
    let in_range = star >= table[0].0 && star <= table[table.len() - 1].1;
    PolarisHalf { label: level_to_label(&map, level, star, table), base, level, in_range }
}

pub fn eval_interval_table(table: &[IntervalRow], star: f64) -> Option<(String, f64)> {
    if table.is_empty() || !star.is_finite() {
        return None;
    }
    let map = build_level_map(table);
    let level = star_to_level(&map, star);
    let label = level_to_label(&map, level, star, table);
    Some((label, level))
}

pub fn estimate_polaris_7k(
    osu_text: &str,
    parsed: &OsuFileParser,
    rate: f64,
    od_flag: OdFlag,
    extended: bool,
) -> Option<PolarisEstimate> {
    let sunny = calculate_sunny(parsed, rate, od_flag, None).ok()?;
    if sunny.column_count != 7.0 || !sunny.star.is_finite() || !sunny.ln_ratio.is_finite() {
        return None;
    }
    let sw = calculate_sunny_window(parsed, osu_text, rate, od_flag, None, true).ok();
    let raw_ln_star = sw.as_ref().map_or(0.0, |w| if w.no_ln { 0.0 } else { w.star });
    let type_breakdown = sw.as_ref().and_then(|w| w.type_breakdown);
    // Matches sunnyWindowEstimator.js:44 (upstream reads parsedResult.lnPartsRatio which is undefined).
    let sw_show_ln = sunny.ln_ratio > 0.15 || (raw_ln_star > 1.5 && raw_ln_star > sunny.star * 0.7);
    let ln_sr = if sw_show_ln && raw_ln_star > 0.0 { raw_ln_star } else { 0.0 };

    let tables = dan_index(7.0)?;
    let rc_table = if extended { tables.rc_extended.unwrap_or(tables.rc_default) } else { tables.rc_default };
    let eff_rate = if rate.is_finite() && rate != 0.0 { rate } else { 1.0 };
    let rc = calibrate_half(rc_table, sunny.star, eff_rate, sunny.ln_ratio, PolarisSide::Rc);
    let ln = tables.ln_default.map(|t| calibrate_half(t, sunny.star, eff_rate, sunny.ln_ratio, PolarisSide::Ln));
    let show_ln = ln.is_some() && sunny.ln_ratio >= 0.15;
    let est_diff = match (&ln, show_ln) {
        (Some(ln_half), true) => format!("{} || {}", rc.label, ln_half.label),
        _ => rc.label.clone(),
    };
    Some(PolarisEstimate { sunny_sr: sunny.star, ln_sr, ln_ratio: sunny.ln_ratio, show_ln, rc, ln, est_diff, type_breakdown })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn both_polaris_curves_are_monotonic() {
        for (b, r) in [repair_polaris_curve(&B_RC_FIT, &R_RC_FIT), repair_polaris_curve(&B_LN_FIT, &R_LN_FIT)] {
            assert!(r.iter().all(|&v| v >= 0.0));
            for f in [0.0, 1.0] {
                for i in 1..POLARIS_LEVEL_KNOTS.len() {
                    let step = (POLARIS_LEVEL_KNOTS[i] - POLARIS_LEVEL_KNOTS[i - 1])
                        + (b[i] - b[i - 1])
                        + f * (r[i] - r[i - 1]);
                    assert!(step >= POLARIS_MIN_LEVEL_STEP - 1e-9);
                }
            }
        }
    }
}
