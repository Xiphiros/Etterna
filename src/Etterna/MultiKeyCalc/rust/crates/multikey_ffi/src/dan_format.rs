#[derive(Clone, Debug)]
pub struct FormattedDan {
    pub has_value: bool,
    pub raw_level: f64,
    pub symbol_key: String,
    pub display_symbol: String,
    pub modifier: String,
    pub full_title: String,
    pub clear_floor: f64,
}

impl FormattedDan {
    pub fn empty() -> Self {
        Self {
            has_value: false,
            raw_level: 0.0,
            symbol_key: String::new(),
            display_symbol: String::new(),
            modifier: String::new(),
            full_title: String::new(),
            clear_floor: 0.0,
        }
    }
}

fn capitalize_word(word: &str) -> String {
    let mut chars = word.chars();
    match chars.next() {
        None => String::new(),
        Some(first) => first.to_uppercase().collect::<String>() + chars.as_str(),
    }
}

fn tier_to_modifier(tier: &str) -> &'static str {
    match tier {
        "low" | "--" => "--",
        "mid/low" | "-" => "-",
        "mid" | "" => "",
        "mid/high" | "+" => "+",
        "high" | "++" => "++",
        _ => "",
    }
}

pub fn format_from_dan_calc(key_count: i32, is_ln: bool, label: &str, variant: Option<&str>, raw_level: f64) -> FormattedDan {
    let sym = label.trim().to_ascii_lowercase();
    let modifier = tier_to_modifier(variant.unwrap_or("")).to_string();
    let family = if is_ln { "LN" } else { "Regular" };
    let title_sym = capitalize_word(&sym);
    let full_title = format!("{key_count}K {family} \u{00B7} {title_sym}{modifier} Dan");
    FormattedDan {
        has_value: true,
        raw_level,
        symbol_key: sym.clone(),
        display_symbol: sym,
        modifier,
        full_title,
        clear_floor: 96.0,
    }
}

pub fn format_from_band_label(key_count: i32, is_ln: bool, band_label: &str, raw_level: f64) -> FormattedDan {
    let trimmed = band_label.trim();
    if trimmed.is_empty() || trimmed == "-" {
        return FormattedDan::empty();
    }
    let (boundary, body) = if let Some(rest) = trimmed.strip_prefix('<') {
        ("<", rest.trim())
    } else if let Some(rest) = trimmed.strip_prefix('>') {
        (">", rest.trim())
    } else {
        ("", trimmed)
    };
    let parts: Vec<&str> = body.split_whitespace().collect();
    if parts.is_empty() {
        return FormattedDan::empty();
    }
    let (base_parts, modifier) = if parts.len() >= 2
        && matches!(parts[parts.len() - 1], "low" | "mid/low" | "mid" | "mid/high" | "high")
    {
        (&parts[..parts.len() - 1], tier_to_modifier(parts[parts.len() - 1]))
    } else {
        (&parts[..], "")
    };
    let sym_raw = base_parts
        .iter()
        .copied()
        .filter(|&w| !matches!(w, "Regular" | "LN" | "Reform" | "Intro" | "Level" | "Lnlism" | "Emik"))
        .collect::<Vec<_>>()
        .join(" ");
    let sym = if sym_raw.is_empty() {
        base_parts.last().copied().unwrap_or("").to_ascii_lowercase()
    } else {
        sym_raw.to_ascii_lowercase()
    };
    let title_sym = sym.split(' ').map(capitalize_word).collect::<Vec<_>>().join(" ");
    let family = if is_ln { "LN" } else { "Regular" };
    let full_title = format!("{key_count}K {family} \u{00B7} {boundary}{title_sym}{modifier} Dan");
    FormattedDan {
        has_value: true,
        raw_level,
        symbol_key: sym.clone(),
        display_symbol: sym,
        modifier: modifier.to_string(),
        full_title,
        clear_floor: 96.0,
    }
}
