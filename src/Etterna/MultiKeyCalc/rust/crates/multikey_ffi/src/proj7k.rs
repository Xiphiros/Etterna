pub const STAR_A: f64 = 0.35061692407081574;
pub const STAR_B: f64 = 0.7563906685450623;

pub const SKILL_SCALE: [(f64, f64); 8] = [
    (0.4966972323519079, 0.8033975307437226),  // rc_jack
    (0.7582764177294805, 0.5949991636969195),  // rc_tech
    (0.39654452985789646, 0.7933308739078072), // rc_speed
    (0.7164813615327359, 0.6921153938852171),  // rc_stamina
    (0.30861008527796946, 0.8089341834249038), // ln_general
    (0.7537352649078002, 0.6855909798750277),  // ln_tech
    (0.5936706615058907, 0.6461171119947136),  // ln_inverse
    (1.5026260041888677, 0.5664022723462133),  // ln_release
];

pub const SKILL_EXPECT: [(f64, f64); 8] = [
    (-0.13263861254207368, 1.010469691127703),
    (0.31230412834018784, 0.7619881572052272),
    (-0.23491667482045256, 1.0534694661923347),
    (-0.17196096898845814, 1.0250211109356844),
    (-0.1632286412979236, 1.0647392277607566),
    (0.031199583234101574, 0.9715814009191315),
    (-0.23790125524209876, 0.9983487819102551),
    (0.28313587947298663, 0.729949832564748),
];

pub const PROJ7K_DAN_STARS: [(&str, f64); 15] = [
    ("0", 3.46), ("1", 3.72), ("2", 4.4), ("3", 4.76), ("4", 5.25),
    ("5", 5.64), ("6", 5.99), ("7", 6.28), ("8", 6.87), ("9", 7.35),
    ("10", 7.76), ("Gamma", 8.63), ("Azimuth", 9.64), ("Zenith", 10.88), ("Stellium", 12.28),
];

const RC_COUNT: usize = 4;
const EPS_RC: f64 = 0.04;
const EPS_LN: f64 = 0.05;
const EPS_TOTAL_LN_SLOPE: f64 = 0.01;
const BETA: f64 = 6.0;
const N0: f64 = 150.0;
const THETA_MIN: f64 = 0.01;
const THETA_MAX: f64 = 1000.0;
const THETA_TOL: f64 = 1e-9;
const L_MIN: f64 = 0.1;
const ROW_TOL: f64 = 0.001;
const LN_CONTEXT_HOLDS: f64 = 2.0;
const DELTA_H: f64 = 0.05;
const K_SAME: f64 = 1.75;
const V_LIM: f64 = 30.0;
const V_POW: f64 = 4.0;
const V_GAIN: f64 = 1.5;
const JACK_HZ: f64 = 13.0;
const JACK_POW: f64 = 8.0;
const JACK_GAIN: f64 = 1.0;
const J_CLIP: f64 = 16.0;
const DELTA_FLOOR: f64 = 0.02;
const DELTA_0: f64 = 0.04;
const DELTA_0_REL: f64 = 0.5;
const DELTA_0_WINDOW: f64 = 2.0;
const K_RING_MID: f64 = 1.0;
const K_MID_IDX: f64 = 0.7;
const K_RING_IDX: f64 = 0.5;
const K_THUMB_IDX: f64 = 0.5;
const K_THUMB_OTHER: f64 = 0.3;
const K_CROSS: f64 = 0.2;
const CHI_0: f64 = 0.15;
const W_REL: f64 = 0.7;
const T_C: f64 = 4.0;
const U_MAX: f64 = 4.0;
const ALPHA_R: f64 = 1.0;
const B_RHYTHM: f64 = 0.15;
const RHYTHM_HORIZON: f64 = 12.0;
const TAU_H: f64 = 4.0;
const GAMMA: f64 = 2.0;
const BURST_KAPPA: f64 = 0.6;
const BURST_WINDOW: f64 = 8.0;
const BURST_TAU: f64 = 1.0;
const BURST_N0: f64 = 60.0;

const SPEED_TAU: f64 = 1.5;
const STAMINA_SUSTAIN: f64 = 20.0;
const STAMINA_REST: f64 = 0.6;
const STAMINA_CHORD_FLOOR: f64 = 0.4;
const STAMINA_CHORD_SPAN: f64 = 1.5;
const TECH_FLOOR: f64 = 0.25;
const TECH_HAND_IRR: f64 = 0.7;
const TECH_RATIO_TOL: f64 = 0.12;
const TECH_MAX_GAP: f64 = 1.0;
const TECH_DIV_LO: f64 = 1.0;
const TECH_DIV_SPAN: f64 = 2.0;
const TECH_DIV_W: f64 = 1.0;
const INVERSE_H_REF: f64 = 2.0;
const INVERSE_POW: f64 = 2.0;
const RELEASE_FLOOR: f64 = 0.2;
const RELEASE_ELL: f64 = 0.3;
const U_LO: f64 = 0.5;
const U_HI: f64 = 2.5;

const CARRIED_RATIOS: [f64; 9] = [1.0, 2.0, 0.5, 3.0, 1.0 / 3.0, 4.0, 0.25, 1.5, 2.0 / 3.0];
const GAP_CLASSES: [f64; 10] = [1.0, 2.0, 0.5, 1.5, 1.0 / 3.0, 2.0 / 3.0, 0.75, 4.0 / 3.0, 4.0, 0.25];
const GAP_CLASS_SHARE: f64 = 0.1;
const DIVERSITY_WINDOW_S: f64 = 1.0;

#[derive(Clone, Copy, Debug)]
pub struct Proj7kProfile {
    pub thumb_right: bool,
    pub total_d: f64,
    pub total_stars: f64,
    pub skill_d: [f64; 8],
    pub skill_stars: [f64; 8],
    pub n_events: usize,
}

#[inline]
pub fn stars_of(d: f64) -> f64 {
    if d > 0.0 { STAR_A * d.powf(STAR_B) } else { 0.0 }
}

#[inline]
pub fn skill_stars_of(idx: usize, d: f64) -> f64 {
    let (a, b) = SKILL_SCALE[idx];
    if d > 0.0 { a * d.powf(b) } else { 0.0 }
}

pub fn proj7k_star_to_level(star: f64) -> f64 {
    if !(star > 0.0) {
        return f64::NEG_INFINITY;
    }
    let x = star.ln();
    let last = PROJ7K_DAN_STARS.len() - 1;
    let mut xs = [0.0f64; 15];
    for (i, &(_, v)) in PROJ7K_DAN_STARS.iter().enumerate() {
        xs[i] = v.ln();
    }
    let mut i = 0usize;
    if x >= xs[last] {
        i = last - 1;
    } else if x > xs[0] {
        while xs[i + 1] <= x {
            i += 1;
        }
    }
    i as f64 + (x - xs[i]) / (xs[i + 1] - xs[i])
}

#[inline]
fn hand_of(thumb: usize) -> [usize; 7] {
    [0, 0, 0, thumb, 1, 1, 1]
}

fn pair_coupling(f: usize, g: usize) -> f64 {
    // 0,6 = ring; 1,5 = mid; 2,4 = idx; 3 = thumb
    const FINGER: [u8; 7] = [0, 1, 2, 3, 2, 1, 0];
    let (a, b) = if FINGER[f] <= FINGER[g] { (FINGER[f], FINGER[g]) } else { (FINGER[g], FINGER[f]) };
    match (a, b) {
        (0, 1) => K_RING_MID,
        (1, 2) => K_MID_IDX,
        (0, 2) => K_RING_IDX,
        (2, 3) => K_THUMB_IDX,
        (0, 3) | (1, 3) => K_THUMB_OTHER,
        _ => 0.0,
    }
}

fn kappa_matrix(thumb: usize) -> [[f64; 7]; 7] {
    let hand = hand_of(thumb);
    let mut k = [[0.0f64; 7]; 7];
    for f in 0..7 {
        for g in 0..7 {
            if f != g && hand[f] == hand[g] {
                k[f][g] = pair_coupling(f, g);
            }
        }
    }
    k
}

fn median(values: &[f64]) -> f64 {
    let mut a = values.to_vec();
    a.sort_by(|x, y| x.total_cmp(y));
    let n = a.len();
    let m = n >> 1;
    if n % 2 == 1 { a[m] } else { 0.5 * (a[m - 1] + a[m]) }
}

#[inline]
fn lower_bound(arr: &[f64], x: f64) -> usize {
    let mut lo = 0usize;
    let mut hi = arr.len();
    while lo < hi {
        let mid = (lo + hi) >> 1;
        if arr[mid] < x { lo = mid + 1; } else { hi = mid; }
    }
    lo
}

#[inline]
fn upper_bound(arr: &[f64], x: f64) -> usize {
    let mut lo = 0usize;
    let mut hi = arr.len();
    while lo < hi {
        let mid = (lo + hi) >> 1;
        if arr[mid] <= x { lo = mid + 1; } else { hi = mid; }
    }
    lo
}

#[inline]
fn smoothstep(z: f64) -> f64 {
    let c = if z < 0.0 { 0.0 } else if z > 1.0 { 1.0 } else { z };
    c * c * (3.0 - 2.0 * c)
}

struct Events {
    n: usize,
    n_rows: usize,
    t: Vec<f64>,
    row: Vec<usize>,
    col: Vec<usize>,
    rel: Vec<u8>,
    obj: Vec<usize>,
    head_row: Vec<isize>,
    tail_row: Vec<isize>,
    is_ln: Vec<u8>,
    held: Vec<[u8; 7]>,
    h: Vec<f64>,
    j: Vec<f64>,
    last: Vec<[f64; 7]>,
    delta0: Vec<f64>,
    u: Vec<f64>,
}

fn preprocess(notes: &[(usize, f64, Option<f64>)], already_sorted: bool) -> Events {
    let mut objs: Vec<(usize, f64, Option<f64>)> = notes
        .iter()
        .map(|&(c, t, e)| (c, t, e.filter(|&et| et - t >= L_MIN)))
        .collect();
    if !already_sorted {
        objs.sort_by(|a, b| a.1.total_cmp(&b.1).then_with(|| a.0.cmp(&b.0)));
    }
    let mut raw: Vec<(f64, usize, u8, usize)> = Vec::with_capacity(objs.len() * 2);
    for (k, &(c, t, e)) in objs.iter().enumerate() {
        raw.push((t, c, 0, k));
        if let Some(et) = e {
            raw.push((et, c, 1, k));
        }
    }
    raw.sort_by(|a, b| a.0.total_cmp(&b.0).then_with(|| a.2.cmp(&b.2)).then_with(|| a.1.cmp(&b.1)));
    let n = raw.len();
    let mut t_rows: Vec<f64> = Vec::with_capacity(n);
    let mut row = vec![0usize; n];
    for i in 0..n {
        let ti = raw[i].0;
        if t_rows.is_empty() || ti - *t_rows.last().unwrap() > ROW_TOL + 1e-12 {
            t_rows.push(ti);
        }
        row[i] = t_rows.len() - 1;
    }
    let n_rows = t_rows.len();
    let mut col = vec![0usize; n];
    let mut rel = vec![0u8; n];
    let mut obj = vec![0usize; n];
    let mut is_ln = vec![0u8; n];
    for i in 0..n {
        col[i] = raw[i].1;
        rel[i] = raw[i].2;
        obj[i] = raw[i].3;
        is_ln[i] = if objs[obj[i]].2.is_some() { 1 } else { 0 };
    }
    let mut head_row = vec![-1isize; objs.len()];
    let mut tail_row = vec![-1isize; objs.len()];
    for i in 0..n {
        if rel[i] != 0 { tail_row[obj[i]] = row[i] as isize; } else { head_row[obj[i]] = row[i] as isize; }
    }
    finish_preprocess(n, n_rows, objs, t_rows, row, col, rel, obj, head_row, tail_row, is_ln)
}

#[allow(clippy::too_many_arguments)]
fn finish_preprocess(
    n: usize, n_rows: usize, objs: Vec<(usize, f64, Option<f64>)>, t_rows: Vec<f64>,
    row: Vec<usize>, col: Vec<usize>, rel: Vec<u8>, obj: Vec<usize>,
    head_row: Vec<isize>, tail_row: Vec<isize>, is_ln: Vec<u8>,
) -> Events {
    let mut diff = vec![[0i32; 7]; n_rows + 1];
    for (k, &(c, _, e)) in objs.iter().enumerate() {
        if e.is_some() && tail_row[k] - head_row[k] > 1 {
            diff[(head_row[k] + 1) as usize][c] += 1;
            diff[tail_row[k] as usize][c] -= 1;
        }
    }
    let mut acc = [0i32; 7];
    let mut held = Vec::with_capacity(n_rows);
    for diff_r in diff.iter().take(n_rows) {
        let mut hr = [0u8; 7];
        for c in 0..7 {
            acc[c] += diff_r[c];
            hr[c] = if acc[c] > 0 { 1 } else { 0 };
        }
        held.push(hr);
    }
    let mut h = vec![0.0f64; n];
    for i in 0..n {
        let hr = held[row[i]];
        let s: u8 = hr.iter().sum();
        h[i] = (s - hr[col[i]]) as f64;
    }
    let mut j = vec![0.0f64; n];
    let mut last_obj: [Option<usize>; 7] = [None; 7];
    for i in 0..n {
        let k = obj[i];
        if rel[i] != 0 {
            j[i] = 1.0 / (t_rows[tail_row[k] as usize] - t_rows[head_row[k] as usize]);
            continue;
        }
        let c = col[i];
        if let Some(prev) = last_obj[c] {
            let e_prime = if objs[prev].2.is_some() {
                t_rows[tail_row[prev] as usize]
            } else {
                t_rows[head_row[prev] as usize] + DELTA_H
            };
            j[i] = 1.0 / DELTA_FLOOR.max(t_rows[row[i]] - e_prime + DELTA_H);
        }
        last_obj[c] = Some(k);
    }
    let mut has = vec![[0u8; 7]; n_rows];
    for i in 0..n {
        has[row[i]][col[i]] = 1;
    }
    let mut cur = [f64::NEG_INFINITY; 7];
    let mut last = Vec::with_capacity(n_rows);
    for r in 0..n_rows {
        for c in 0..7 {
            if has[r][c] != 0 { cur[c] = t_rows[r]; }
        }
        last.push(cur);
    }
    let delta0 = local_delta0(&t_rows);
    let u = rhythm_surprise(&t_rows);
    Events { n, n_rows, t: t_rows, row, col, rel, obj, head_row, tail_row, is_ln, held, h, j, last, delta0, u }
}

fn local_delta0(t_rows: &[f64]) -> Vec<f64> {
    let n = t_rows.len();
    let mut iv = vec![1.0f64; n];
    for r in 1..n {
        iv[r] = t_rows[r] - t_rows[r - 1];
    }
    let mut out = vec![0.0f64; n];
    for r in 0..n {
        if r == 0 {
            out[r] = DELTA_0;
        } else {
            let lo = lower_bound(t_rows, t_rows[r] - DELTA_0_WINDOW).max(1);
            out[r] = DELTA_0_REL * median(&iv[lo..=r]);
        }
    }
    out
}

fn rhythm_surprise(t_rows: &[f64]) -> Vec<f64> {
    let n = t_rows.len();
    let mut u = vec![0.0f64; n];
    if n < 2 {
        return u;
    }
    let mut ell = vec![0.0f64; n];
    for r in 1..n {
        ell[r] = (t_rows[r] - t_rows[r - 1]).log2();
    }
    let floor = ALPHA_R * 2.0f64.powf(-U_MAX);
    let two_b2 = 2.0 * B_RHYTHM * B_RHYTHM;
    let mut lo = 1usize;
    for r in 1..n {
        while lo < r && t_rows[r] - t_rows[lo] > RHYTHM_HORIZON * T_C {
            lo += 1;
        }
        let rho = if lo < r {
            let mut num = 0.0;
            let mut ws = 0.0;
            for q in lo..r {
                let w = (-(t_rows[r] - t_rows[q]) / T_C).exp();
                let dl = ell[r] - ell[q];
                num += w * (-(dl * dl) / two_b2).exp();
                ws += w;
            }
            (num + floor) / (ws + ALPHA_R)
        } else {
            floor / ALPHA_R
        };
        u[r] = U_MAX.min(-rho.log2());
    }
    u
}

#[inline]
fn psi(dt: f64, d0: f64) -> f64 {
    if dt.is_finite() { dt / (dt * dt + d0 * d0) } else { 0.0 }
}

#[inline]
fn rise(x: f64, lim: f64, power: f64, gain: f64) -> f64 {
    let z = (x / lim).powf(power);
    1.0 + gain * if z.is_finite() { z / (1.0 + z) } else { 1.0 }
}

fn accumulate(ev: &Events, hand: &[usize; 7], v: &[f64], tau: f64) -> Vec<f64> {
    let mut eh = [0.0f64; 2];
    let mut th = [f64::NAN; 2];
    let mut out = vec![0.0f64; ev.n];
    let mut i0 = 0usize;
    while i0 < ev.n {
        let r = ev.row[i0];
        let mut i1 = i0;
        while i1 < ev.n && ev.row[i1] == r {
            i1 += 1;
        }
        let tr = ev.t[r];
        let mut hand_in = [0.0f64; 2];
        let mut hit = [false; 2];
        for i in i0..i1 {
            let hh = hand[ev.col[i]];
            hand_in[hh] += v[i].powf(GAMMA);
            hit[hh] = true;
        }
        for hh in 0..2 {
            if hit[hh] {
                let phi = if th[hh].is_nan() { 0.0 } else { (-(tr - th[hh]) / tau).exp() };
                eh[hh] = eh[hh] * phi + (1.0 - phi) * hand_in[hh];
                th[hh] = tr;
            }
        }
        for i in i0..i1 {
            out[i] = eh[hand[ev.col[i]]];
        }
        i0 = i1;
    }
    out
}

struct HandDemand {
    thumb: usize,
    hand: [usize; 7],
    v: Vec<f64>,
    d: Vec<f64>,
    d_burst: Vec<f64>,
    v_same: Vec<f64>,
    v_rate: Vec<f64>,
}

fn hand_demand(ev: &Events, thumb: usize) -> HandDemand {
    let hand = hand_of(thumb);
    let k_mat = kappa_matrix(thumb);
    let mut psi_rows = Vec::with_capacity(ev.n_rows);
    let mut last_hand = Vec::with_capacity(ev.n_rows);
    for r in 0..ev.n_rows {
        let lp = if r == 0 { [f64::NEG_INFINITY; 7] } else { ev.last[r - 1] };
        let mut ps = [0.0f64; 7];
        let mut lh = [f64::NEG_INFINITY; 2];
        for c in 0..7 {
            ps[c] = psi(ev.t[r] - lp[c], ev.delta0[r]);
            if lp[c] > lh[hand[c]] {
                lh[hand[c]] = lp[c];
            }
        }
        psi_rows.push(ps);
        last_hand.push(lh);
    }
    let mut v = vec![0.0f64; ev.n];
    let mut v_same = vec![0.0f64; ev.n];
    let mut v_rate = vec![0.0f64; ev.n];
    for i in 0..ev.n {
        let ri = ev.row[i];
        let ci = ev.col[i];
        let kc = &k_mat[ci];
        let mut x = 0.0;
        let mut hc = 0.0;
        for c in 0..7 {
            x += kc[c] * psi_rows[ri][c];
            hc += kc[c] * ev.held[ri][c] as f64;
        }
        let o = K_CROSS * psi(ev.t[ri] - last_hand[ri][1 - hand[ci]], ev.delta0[ri]);
        let cc = 1.0 + CHI_0 * hc;
        let is_rel = ev.rel[i] == 1;
        let omega = if is_rel { W_REL } else { 1.0 };
        let kj = if is_rel { 1.0 } else { K_SAME };
        let jj = if is_rel { ev.j[i] } else { ev.j[i].min(J_CLIP) };
        let v0 = omega * (kj * jj + x + o) * cc;
        let rs = rise(v0, V_LIM, V_POW, V_GAIN);
        let mini = if is_rel { 0.0 } else { K_SAME * jj * (rise(jj, JACK_HZ, JACK_POW, JACK_GAIN) - 1.0) * cc };
        v[i] = v0 * rs + mini;
        v_same[i] = omega * kj * jj * cc * rs + mini;
        v_rate[i] = omega * (x + o) * cc * rs;
    }
    let d: Vec<f64> = accumulate(ev, &hand, &v, TAU_H).into_iter().map(|e| e.powf(1.0 / GAMMA)).collect();
    let d_burst: Vec<f64> = accumulate(ev, &hand, &v, BURST_TAU).into_iter().map(|e| e.powf(1.0 / GAMMA)).collect();
    HandDemand { thumb, hand, v, d, d_burst, v_same, v_rate }
}

#[inline]
fn loss_at(lnd: f64, ln_theta: f64) -> f64 {
    1.0 / (1.0 + (-BETA * (lnd - ln_theta)).exp())
}

fn solve(lnd: &[f64], eps: f64, n0: f64, from: usize, to: usize) -> f64 {
    let w_total = (to - from) as f64;
    let mut w_pos = 0.0;
    for &x in &lnd[from..to] {
        if x > f64::NEG_INFINITY {
            w_pos += 1.0;
        }
    }
    let target = eps * (w_total + n0);
    if w_pos <= target {
        return 0.0;
    }
    let mut lo = THETA_MIN.ln();
    let mut hi = THETA_MAX.ln();
    let g = |lt: f64| -> f64 {
        let mut s = 0.0;
        for &x in &lnd[from..to] {
            s += loss_at(x, lt);
        }
        s - target
    };
    if g(lo) <= 0.0 {
        return THETA_MIN;
    }
    if g(hi) >= 0.0 {
        return THETA_MAX;
    }
    while hi - lo > THETA_TOL {
        let mid = 0.5 * (lo + hi);
        if g(mid) > 0.0 { lo = mid; } else { hi = mid; }
    }
    (0.5 * (lo + hi)).exp()
}

fn burst(ev: &Events, dem: &HandDemand, d: f64, eps: f64) -> f64 {
    if BURST_KAPPA <= 0.0 || d <= 0.0 || ev.n == 0 {
        return 0.0;
    }
    let lnd: Vec<f64> = dem.d_burst.iter().map(|&x| x.ln()).collect();
    let t_ev: Vec<f64> = (0..ev.n).map(|i| ev.t[ev.row[i]]).collect();
    let t0_base = ev.t[0];
    let step = BURST_WINDOW / 4.0;
    let span = ev.t[ev.n_rows - 1] + 1e-9 - t0_base;
    if !span.is_finite() || span < 0.0 {
        return 0.0;
    }
    let count = (span / step).ceil() as usize;
    let mut best = 0.0f64;
    let mut s = 0usize;
    while s < count {
        let t0 = t0_base + s as f64 * step;
        let from = lower_bound(&t_ev, t0);
        if from >= ev.n {
            break;
        }
        let to = lower_bound(&t_ev, t0 + BURST_WINDOW);
        if to > from {
            best = best.max(solve(&lnd, eps, BURST_N0, from, to));
            s += 1;
        } else {
            let min_s = ((t_ev[from] - BURST_WINDOW - t0_base) / step).floor();
            let jump = if min_s.is_finite() && min_s > 0.0 {
                (min_s as usize).saturating_sub(1)
            } else {
                0
            };
            s = jump.max(s + 1);
        }
    }
    BURST_KAPPA * best
}

fn ln_context(ev: &Events) -> Vec<f64> {
    (0..ev.n)
        .map(|i| (ev.is_ln[i] as f64).max((ev.h[i] / LN_CONTEXT_HOLDS).min(1.0)))
        .collect()
}

fn near_class(ratio: f64, classes: &[f64], tol: f64) -> i32 {
    for (c, &cls) in classes.iter().enumerate() {
        if (ratio - cls).abs() <= tol * cls {
            return c as i32;
        }
    }
    -1
}

fn press_rows<F: Fn(usize) -> bool>(ev: &Events, keep: F) -> Vec<usize> {
    let mut rows = Vec::new();
    for i in 0..ev.n {
        if ev.rel[i] == 0 && keep(i) && rows.last().copied() != Some(ev.row[i]) {
            rows.push(ev.row[i]);
        }
    }
    rows
}

fn snap_diversity(ev: &Events) -> Vec<f64> {
    let mut out = vec![0.0f64; ev.n];
    let rows = press_rows(ev, |_| true);
    if rows.len() < 3 {
        return out;
    }
    let t: Vec<f64> = rows.iter().map(|&r| ev.t[r]).collect();
    let gaps: Vec<f64> = (1..t.len()).map(|k| t[k] - t[k - 1]).collect();
    let mut div = vec![0.0f64; ev.n_rows];
    let mut g_buf = Vec::new();
    for k in 0..rows.len() {
        let lo = lower_bound(&t, t[k] - DIVERSITY_WINDOW_S);
        let hi = upper_bound(&t, t[k] + DIVERSITY_WINDOW_S);
        g_buf.clear();
        if hi > 1 && lo < hi - 1 {
            for &x in &gaps[lo..(hi - 1).min(gaps.len())] {
                if x > 0.0 { g_buf.push(x); }
            }
        }
        if g_buf.len() < 4 {
            continue;
        }
        let med = median(&g_buf);
        let mut counts = [0usize; 11]; // 0..10 for GAP_CLASSES, slot 10 for -1
        for &x in &g_buf {
            let cls = near_class(x / med, &GAP_CLASSES, TECH_RATIO_TOL);
            let slot = if cls < 0 { 10 } else { cls as usize };
            counts[slot] += 1;
        }
        let mut d = 0.0;
        let denom = g_buf.len() as f64;
        for &cnt in &counts {
            if cnt > 0 && cnt as f64 / denom >= GAP_CLASS_SHARE {
                d += 1.0;
            }
        }
        div[rows[k]] = d;
    }
    for i in 0..ev.n {
        out[i] = div[ev.row[i]];
    }
    out
}

fn hand_irregular(ev: &Events, hand: &[usize; 7]) -> Vec<f64> {
    let mut out = vec![0.0f64; ev.n];
    for hh in 0..2 {
        let rows = press_rows(ev, |i| hand[ev.col[i]] == hh);
        if rows.len() < 3 {
            continue;
        }
        let mut bad_of_row = vec![0u8; ev.n_rows];
        for k in 2..rows.len() {
            let g0 = ev.t[rows[k - 1]] - ev.t[rows[k - 2]];
            let g1 = ev.t[rows[k]] - ev.t[rows[k - 1]];
            if g0 > 0.0 && g1 > 0.0 && g1 <= TECH_MAX_GAP && near_class(g1 / g0, &CARRIED_RATIOS, TECH_RATIO_TOL) < 0 {
                bad_of_row[rows[k]] = 1;
            }
        }
        for i in 0..ev.n {
            if ev.rel[i] == 0 && hand[ev.col[i]] == hh {
                out[i] = bad_of_row[ev.row[i]] as f64;
            }
        }
    }
    out
}

fn run_since_rest(ev: &Events, hand: &[usize; 7]) -> Vec<f64> {
    let mut out = vec![0.0f64; ev.n];
    let mut start = [f64::NAN; 2];
    let mut last = [f64::NAN; 2];
    for i in 0..ev.n {
        let hh = hand[ev.col[i]];
        let t = ev.t[ev.row[i]];
        if last[hh].is_nan() || t - last[hh] > STAMINA_REST {
            start[hh] = t;
        }
        last[hh] = t;
        out[i] = t - start[hh];
    }
    out
}

fn skill_demands(ev: &Events, dem: &HandDemand, lam: &[f64]) -> [f64; 8] {
    let q_hand = hand_irregular(ev, &dem.hand);
    let div = snap_diversity(ev);
    let run = run_since_rest(ev, &dem.hand);
    let mut press_count = vec![0.0f64; ev.n_rows];
    for i in 0..ev.n {
        if ev.rel[i] == 0 {
            press_count[ev.row[i]] += 1.0;
        }
    }
    let mut costs: [Vec<f64>; 8] = std::array::from_fn(|_| vec![0.0f64; ev.n]);
    for i in 0..ev.n {
        let rc = 1.0 - lam[i];
        let v = dem.v[i];
        let q_u = smoothstep((ev.u[ev.row[i]] - U_LO) / (U_HI - U_LO));
        let q_h = TECH_HAND_IRR * q_hand[i];
        let q_div = ((div[i] - TECH_DIV_LO) / TECH_DIV_SPAN).clamp(0.0, 1.0);
        let irregular = TECH_FLOOR + (1.0 - TECH_FLOOR) * q_u.max(q_h).max(TECH_DIV_W * q_div);
        let irregular_ln = TECH_FLOOR + (1.0 - TECH_FLOOR) * q_u.max(q_h);
        let sustain = (run[i] / STAMINA_SUSTAIN).min(1.0);
        let chord = STAMINA_CHORD_FLOOR
            + (1.0 - STAMINA_CHORD_FLOOR) * ((press_count[ev.row[i]] - 1.0) / STAMINA_CHORD_SPAN).min(1.0);
        let q_inv = if ev.rel[i] != 0 { 0.0 } else { (ev.h[i] / INVERSE_H_REF).min(1.0).powf(INVERSE_POW) };
        let tr = ev.tail_row[ev.obj[i]];
        let isolated = ev.is_ln[i] != 0 && tr >= 0 && press_count[tr as usize] == 0.0;
        let q_rel = if isolated {
            let hr = ev.head_row[ev.obj[i]].max(0) as usize;
            let ell = ev.t[tr as usize] - ev.t[hr];
            let precise = if ev.rel[i] != 0 { (RELEASE_ELL / ell.max(1e-3)).min(1.0) } else { 0.0 };
            RELEASE_FLOOR + (1.0 - RELEASE_FLOOR) * precise
        } else {
            0.0
        };
        costs[0][i] = dem.v_same[i] * rc;
        costs[1][i] = v * irregular * rc;
        costs[2][i] = dem.v_rate[i] * rc;
        costs[3][i] = dem.v_rate[i] * sustain * chord * rc;
        costs[4][i] = v * lam[i];
        costs[5][i] = v * irregular_ln * lam[i];
        costs[6][i] = v * q_inv * lam[i];
        costs[7][i] = v * q_rel * lam[i];
    }
    let mut out = [0.0f64; 8];
    for k in 0..8 {
        let tau = if k == 2 { SPEED_TAU } else { TAU_H };
        let acc = accumulate(ev, &dem.hand, &costs[k], tau);
        let lnd: Vec<f64> = acc.into_iter().map(|e| e.powf(1.0 / GAMMA).ln()).collect();
        let eps = if k < RC_COUNT { EPS_RC } else { EPS_LN };
        out[k] = solve(&lnd, eps, N0, 0, ev.n);
    }
    out
}

fn evaluate_inner(notes: &[(usize, f64, Option<f64>)], already_sorted: bool) -> Option<Proj7kProfile> {
    if notes.is_empty() {
        return None;
    }
    let ev = preprocess(notes, already_sorted);
    if ev.n == 0 {
        return None;
    }
    let lam = ln_context(&ev);
    let lam_mean: f64 = lam.iter().sum::<f64>() / ev.n as f64;
    let eps_total = EPS_RC + EPS_TOTAL_LN_SLOPE * lam_mean;

    let mut best_d = f64::INFINITY;
    let mut best_dem: Option<HandDemand> = None;
    for thumb in [0usize, 1usize] {
        let dem = hand_demand(&ev, thumb);
        let lnd: Vec<f64> = dem.d.iter().map(|&x| x.ln()).collect();
        let d = solve(&lnd, eps_total, N0, 0, ev.n);
        if best_dem.is_none() || d < best_d {
            best_d = d;
            best_dem = Some(dem);
        }
    }
    let dem = best_dem?;
    let total_d = best_d.max(burst(&ev, &dem, best_d, eps_total));
    let total_stars = stars_of(total_d);
    let skill_d = skill_demands(&ev, &dem, &lam);
    let mut skill_stars = [0.0f64; 8];
    for k in 0..8 {
        skill_stars[k] = skill_stars_of(k, skill_d[k]);
    }
    Some(Proj7kProfile {
        thumb_right: dem.thumb == 1,
        total_d,
        total_stars,
        skill_d,
        skill_stars,
        n_events: ev.n,
    })
}

pub fn evaluate_notes(notes: &[(usize, f64, Option<f64>)]) -> Option<Proj7kProfile> {
    evaluate_inner(notes, false)
}

pub fn sweep_proj7k_14_rates(notes_ms: &[(usize, f64, Option<f64>)]) -> Option<[Proj7kProfile; 14]> {
    if notes_ms.is_empty() {
        return None;
    }
    let mut sorted = notes_ms.to_vec();
    sorted.sort_by(|a, b| a.1.total_cmp(&b.1).then_with(|| a.0.cmp(&b.0)));
    let mut scaled = Vec::with_capacity(sorted.len());
    let mut out = Vec::with_capacity(14);
    for idx in 0..14 {
        let rate = (7 + idx) as f64 / 10.0;
        scaled.clear();
        for &(c, h, t) in &sorted {
            scaled.push((c, h / rate / 1000.0, t.map(|et| et / rate / 1000.0)));
        }
        out.push(evaluate_inner(&scaled, true)?);
    }
    out.try_into().ok()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn proj7k_monotonic_with_rate() {
        let mut notes = Vec::new();
        for i in 0..300usize {
            let col = i % 7;
            let h = i as f64 * 100.0;
            notes.push((col, h, None));
        }
        let sweep = sweep_proj7k_14_rates(&notes).expect("sweep");
        assert!(sweep[0].total_stars > 0.0);
        assert!(sweep[13].total_stars > sweep[3].total_stars);
        assert!(sweep[3].total_stars > sweep[0].total_stars);
    }
}
