//! Fuzzy server search with RU/EN country/city/brand aliases, Smart Connect selection, and routing presets.

use serde::{Deserialize, Serialize};

use crate::country::{
    brand_match_score, find_country_by_iso2, infer_country_code, matching_countries_for_token,
    normalize_search_text,
};
use crate::models::{
    AppSettings, RoutingAction, RoutingMatchType, RoutingRule, ServerProfile, SplitTunnelMode,
};

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct FuzzyProfileMatch {
    pub profile: ServerProfile,
    pub score: u32,
    pub country_code: Option<String>,
    pub protocol: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct FuzzySearchResult {
    pub query: String,
    pub matches: Vec<FuzzyProfileMatch>,
    pub matched_toggles: Vec<String>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RoutingPreset {
    AllExceptRu,
    AllTraffic,
    SelectedServicesOnly,
}

impl RoutingPreset {
    pub fn parse(id: &str) -> Option<Self> {
        match id.trim().to_ascii_lowercase().as_str() {
            "all_except_ru" | "except_ru" | "bypass_ru" => Some(Self::AllExceptRu),
            "all_traffic" | "all" | "global" => Some(Self::AllTraffic),
            "selected_services" | "selected_services_only" | "split_proxy" => {
                Some(Self::SelectedServicesOnly)
            }
            _ => None,
        }
    }
}

const TOGGLE_SYNONYMS: &[(&str, &[&str])] = &[
    (
        "kill_switch",
        &["кс", "килл", "блок", "защита", "ks", "kill", "killswitch", "firewall"],
    ),
    ("tun", &["тун", "туннель", "tun", "wintun"]),
    ("system_proxy", &["прокси", "proxy", "wininet"]),
    ("hide_ip", &["скрыт", "маск", "стрим", "hide", "streamer", "ip"]),
];

fn infer_protocol(profile: &ServerProfile) -> String {
    if let Some(ref raw) = profile.raw_link {
        if let Some((scheme, _)) = raw.split_once("://") {
            let s = scheme.trim().to_ascii_lowercase();
            if !s.is_empty() {
                return s;
            }
        }
    }
    profile.backend.display_name().to_ascii_lowercase()
}

fn contains_whole_word(text: &str, word: &str) -> bool {
    if word.is_empty() {
        return false;
    }
    let mut start = 0usize;
    while let Some(rel) = text[start..].find(word) {
        let idx = start + rel;
        let end = idx + word.len();
        let left_ok = text[..idx].chars().next_back().is_none_or(|c| !c.is_alphanumeric());
        let right_ok = text[end..].chars().next().is_none_or(|c| !c.is_alphanumeric());
        if left_ok && right_ok {
            return true;
        }
        if let Some(step) = text[idx..].chars().next().map(char::len_utf8) {
            start = idx + step;
        } else {
            break;
        }
    }
    false
}

fn subsequence_score(query: &str, text: &str) -> Option<u32> {
    if query.is_empty() {
        return Some(1);
    }
    let q_chars: Vec<char> = query.chars().collect();
    if q_chars.len() <= 2 {
        return None;
    }
    let mut qi = 0usize;
    let mut streak = 0u32;
    let mut score = 0u32;

    for tc in text.chars() {
        if qi < q_chars.len() && tc == q_chars[qi] {
            streak += 1;
            score += 5 + streak * 3;
            qi += 1;
            if qi == q_chars.len() {
                return Some(score);
            }
        } else {
            streak = 0;
        }
    }
    None
}

fn score_token_against_profile(
    token: &str,
    name_norm: &str,
    search_haystack: &str,
    brand_haystack: &str,
    country_code: Option<&str>,
) -> u32 {
    let char_len = token.chars().count();
    let mut best = 0u32;

    // 1. Canonical country catalog match (handles RU->EN, EN->RU, ISO-2/3, cities, flag emojis)
    if let Some(cc) = country_code {
        let matched_countries = matching_countries_for_token(token);
        if matched_countries.iter().any(|c| c.iso2.eq_ignore_ascii_case(cc)) {
            best = best.max(96);
        }
    }

    // 2. Brand / relay match (e.g., "vk" / "вк" / "вконтакте" -> "VK — #4", never faking RU)
    let brand_score = brand_match_score(token, brand_haystack);
    if brand_score > 0 {
        best = best.max(brand_score);
    }

    // 3. Direct text matching with word-boundary protection for short 2-char tokens
    if char_len <= 2 {
        if name_norm == token {
            best = best.max(120);
        } else if contains_whole_word(search_haystack, token) {
            best = best.max(90);
        }
        return best;
    }

    if name_norm == token {
        best = best.max(120);
    } else if name_norm.starts_with(token) {
        best = best.max(105);
    } else if contains_whole_word(search_haystack, token) {
        best = best.max(92);
    } else if search_haystack.contains(token) {
        best = best.max(82);
    } else if let Some(sub) = subsequence_score(token, name_norm) {
        best = best.max(sub.min(60));
    }
    best
}

/// Searches `profiles` with case-insensitive fuzzy matching and full ISO-3166 RU/EN/city/brand aliases.
pub fn fuzzy_search_profiles(profiles: &[ServerProfile], query: &str) -> FuzzySearchResult {
    let normalized_query = normalize_search_text(query.trim());
    let tokens: Vec<&str> = normalized_query.split_whitespace().collect();

    let mut matched_toggles = Vec::new();
    for &(toggle_id, triggers) in TOGGLE_SYNONYMS {
        let hit = tokens.iter().any(|tok| {
            triggers
                .iter()
                .any(|trig| trig.starts_with(tok) || (tok.chars().count() >= 3 && tok.starts_with(trig)))
        });
        if hit {
            matched_toggles.push(toggle_id.to_string());
        }
    }

    // Precompute multi-word country phrase match for queries like "united states" or "санкт петербург"
    let full_query_countries = if tokens.len() >= 2 {
        matching_countries_for_token(&normalized_query)
    } else {
        Vec::new()
    };

    let mut matches = Vec::new();
    for profile in profiles {
        let protocol = infer_protocol(profile);
        let country_code = infer_country_code(profile);
        let mut enriched_profile = profile.clone();
        if enriched_profile.country_code.is_none() {
            enriched_profile.country_code = country_code.clone();
        }

        if tokens.is_empty() {
            matches.push(FuzzyProfileMatch {
                profile: enriched_profile,
                score: if profile.is_favorite { 10 } else { 1 },
                country_code,
                protocol,
            });
            continue;
        }

        let name_norm = normalize_search_text(&profile.name);
        let group_norm = normalize_search_text(&profile.group);
        let host_norm = normalize_search_text(profile.host.as_deref().unwrap_or_default());
        let cc_norm = country_code.as_deref().unwrap_or_default().to_ascii_lowercase();

        let (country_en, country_ru) = country_code
            .as_deref()
            .and_then(find_country_by_iso2)
            .map(|c| (normalize_search_text(c.en_name), normalize_search_text(c.ru_name)))
            .unwrap_or_default();

        let brand_haystack = format!("{} {} {}", name_norm, group_norm, host_norm);
        let search_haystack = format!(
            "{} {} {} {} {} {} {}",
            name_norm, group_norm, host_norm, protocol, cc_norm, country_en, country_ru
        );

        let full_phrase_country_hit = !full_query_countries.is_empty()
            && country_code
                .as_deref()
                .is_some_and(|cc| full_query_countries.iter().any(|c| c.iso2.eq_ignore_ascii_case(cc)));
        let full_phrase_brand_score = if tokens.len() >= 2 {
            brand_match_score(&normalized_query, &brand_haystack)
        } else {
            0
        };

        let mut total_score = 0u32;
        let mut all_matched = true;

        if full_phrase_country_hit {
            total_score = 110;
        } else if full_phrase_brand_score > 0 {
            total_score = full_phrase_brand_score;
        } else {
            for tok in &tokens {
                let s = score_token_against_profile(
                    tok,
                    &name_norm,
                    &search_haystack,
                    &brand_haystack,
                    country_code.as_deref(),
                );
                if s == 0 {
                    all_matched = false;
                    break;
                }
                total_score = total_score.saturating_add(s);
            }
        }

        if all_matched {
            if profile.is_favorite {
                total_score = total_score.saturating_add(5);
            }
            matches.push(FuzzyProfileMatch {
                profile: enriched_profile,
                score: total_score,
                country_code,
                protocol,
            });
        }
    }

    matches.sort_by(|a, b| {
        b.score
            .cmp(&a.score)
            .then_with(|| b.profile.is_favorite.cmp(&a.profile.is_favorite))
            .then_with(|| {
                let la = a.profile.last_latency_ms.filter(|&v| v > 0).unwrap_or(i64::MAX);
                let lb = b.profile.last_latency_ms.filter(|&v| v > 0).unwrap_or(i64::MAX);
                la.cmp(&lb)
            })
            .then_with(|| a.profile.name.cmp(&b.profile.name))
    });

    FuzzySearchResult {
        query: query.to_string(),
        matches,
        matched_toggles,
    }
}

/// Selects the best profile for Smart Connect: lowest strictly positive `last_latency_ms`.
pub fn select_smart_connect_profile(profiles: &[ServerProfile]) -> Option<&ServerProfile> {
    if profiles.is_empty() {
        return None;
    }

    if let Some(best_measured) = profiles
        .iter()
        .filter(|p| p.last_latency_ms.is_some_and(|ms| ms > 0))
        .min_by(|a, b| {
            let la = a.last_latency_ms.unwrap_or(i64::MAX);
            let lb = b.last_latency_ms.unwrap_or(i64::MAX);
            la.cmp(&lb)
                .then_with(|| b.is_favorite.cmp(&a.is_favorite))
                .then_with(|| a.name.cmp(&b.name))
        })
    {
        return Some(best_measured);
    }

    profiles
        .iter()
        .find(|p| p.is_favorite)
        .or_else(|| profiles.first())
}

/// Applies a quick routing preset to `AppSettings` without modifying TUN or System Proxy switches.
pub fn apply_routing_preset(settings: &mut AppSettings, preset: RoutingPreset) {
    match preset {
        RoutingPreset::AllExceptRu => {
            settings.bypass_local_networks = true;
            settings.bypass_ru = true;
            settings.split_tunneling.enabled = false;
            settings.routing_rules = vec![
                RoutingRule::new("ru", RoutingMatchType::DomainSuffix, RoutingAction::Direct),
                RoutingRule::new("рф", RoutingMatchType::DomainSuffix, RoutingAction::Direct),
                RoutingRule::new(
                    "gosuslugi.ru",
                    RoutingMatchType::DomainSuffix,
                    RoutingAction::Direct,
                ),
            ];
        }
        RoutingPreset::AllTraffic => {
            settings.bypass_local_networks = true;
            settings.bypass_ru = false;
            settings.split_tunneling.enabled = false;
            settings.routing_rules.retain(|r| {
                !(r.action == RoutingAction::Direct
                    && r.match_type == RoutingMatchType::DomainSuffix
                    && (r.value.eq_ignore_ascii_case("ru")
                        || r.value == "рф"
                        || r.value.eq_ignore_ascii_case("gosuslugi.ru")))
            });
        }
        RoutingPreset::SelectedServicesOnly => {
            settings.bypass_local_networks = true;
            settings.split_tunneling.enabled = true;
            settings.split_tunneling.mode = SplitTunnelMode::ProxySelected;
            if settings.split_tunneling.apps.is_empty() {
                settings.split_tunneling.apps = vec![
                    "Discord.exe".to_string(),
                    "Telegram.exe".to_string(),
                    "chrome.exe".to_string(),
                ];
            }
        }
    }
    settings.updated_at_utc = chrono::Utc::now();
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::models::BackendKind;

    fn make_profile(name: &str, host: &str, link: &str, latency: Option<i64>) -> ServerProfile {
        let mut p = ServerProfile::new(name, BackendKind::Xray, host, 443);
        p.raw_link = Some(link.to_string());
        p.last_latency_ms = latency;
        p
    }

    #[test]
    fn test_fuzzy_search_ru_en_synonyms_and_toggles() {
        let profiles = vec![
            make_profile("Amsterdam #1", "nl1.example.com", "vless://a@nl1.example.com:443#NL", Some(45)),
            make_profile("Frankfurt Fast", "de1.example.com", "trojan://b@de1.example.com:443#DE", Some(30)),
            make_profile("New York Core", "us1.example.com", "vmess://c@us1.example.com:443#US", Some(120)),
        ];

        for q in ["nl", "гол", "голлан", "амст", "нидер"] {
            let res = fuzzy_search_profiles(&profiles, q);
            assert!(
                res.matches.iter().any(|m| m.profile.name == "Amsterdam #1"),
                "query '{}' should match Amsterdam #1",
                q
            );
        }

        for q in ["de", "герм", "франк"] {
            let res = fuzzy_search_profiles(&profiles, q);
            assert!(
                res.matches.iter().any(|m| m.profile.name == "Frankfurt Fast"),
                "query '{}' should match Frankfurt Fast",
                q
            );
        }

        for q in ["us", "сша"] {
            let res = fuzzy_search_profiles(&profiles, q);
            assert!(
                res.matches.iter().any(|m| m.profile.name == "New York Core"),
                "query '{}' should match New York Core",
                q
            );
        }

        for q in ["кс", "килл", "блок", "защита"] {
            let res = fuzzy_search_profiles(&profiles, q);
            assert!(
                res.matched_toggles.contains(&"kill_switch".to_string()),
                "query '{}' should detect kill_switch toggle intent",
                q
            );
        }

        assert!(fuzzy_search_profiles(&profiles, "тун").matched_toggles.contains(&"tun".to_string()));
        assert!(fuzzy_search_profiles(&profiles, "прокси").matched_toggles.contains(&"system_proxy".to_string()));
    }

    #[test]
    fn test_fuzzy_search_extended_countries_and_vk_brand() {
        let profiles = vec![
            make_profile("Canada — #18", "node18.example.com", "vless://a@node18.example.com:443#CA", Some(90)),
            make_profile("Switzerland — #22", "node22.example.com", "vless://a@node22.example.com:443#CH", Some(50)),
            make_profile("Spain — #30", "node30.example.com", "vless://a@node30.example.com:443#ES", Some(60)),
            make_profile("Greece — #38", "node38.example.com", "vless://a@node38.example.com:443#GR", Some(70)),
            make_profile("Italy — #40", "node40.example.com", "vless://a@node40.example.com:443#IT", Some(55)),
            make_profile("The Netherlands — #44", "node44.example.com", "vless://a@node44.example.com:443#NL", Some(40)),
            make_profile("Poland — #53", "node53.example.com", "vless://a@node53.example.com:443#PL", Some(35)),
            make_profile("United States — #59", "node59.example.com", "vless://a@node59.example.com:443#US", Some(110)),
            make_profile("Russia — Moscow #1", "msk.example.com", "vless://a@msk.example.com:443#RU", Some(12)),
            make_profile("VK — #4", "relay4.example.com", "vless://a@relay4.example.com:443#VK", Some(15)),
        ];

        assert!(fuzzy_search_profiles(&profiles, "испания").matches.iter().any(|m| m.profile.name == "Spain — #30"));
        assert!(fuzzy_search_profiles(&profiles, "греция").matches.iter().any(|m| m.profile.name == "Greece — #38"));
        assert!(fuzzy_search_profiles(&profiles, "италия").matches.iter().any(|m| m.profile.name == "Italy — #40"));
        assert!(fuzzy_search_profiles(&profiles, "канада").matches.iter().any(|m| m.profile.name == "Canada — #18"));
        assert!(fuzzy_search_profiles(&profiles, "швейцария").matches.iter().any(|m| m.profile.name == "Switzerland — #22"));
        assert!(fuzzy_search_profiles(&profiles, "россия").matches.iter().any(|m| m.profile.name == "Russia — Moscow #1"));
        assert!(fuzzy_search_profiles(&profiles, "рф").matches.iter().any(|m| m.profile.name == "Russia — Moscow #1"));

        // VK Cloud nodes default to Russia when no explicit country is given, and remain searchable by brand
        for q in ["vk", "вк", "вконтакте", "vk cloud", "россия", "рф", "russia", "ru"] {
            let res = fuzzy_search_profiles(&profiles, q);
            assert!(
                res.matches.iter().any(|m| m.profile.name == "VK — #4"),
                "query '{}' should match VK — #4",
                q
            );
        }
        let vk_germany = vec![make_profile("VK — Germany", "vk-de.example.com", "vless://a@vk-de.example.com:443#VK-DE", Some(35))];
        assert_eq!(
            fuzzy_search_profiles(&vk_germany, "германия").matches.first().and_then(|m| m.country_code.as_deref()),
            Some("de"),
            "VK — Germany must keep explicit country 'de'"
        );
        assert!(
            fuzzy_search_profiles(&vk_germany, "россия").matches.is_empty(),
            "VK — Germany must NOT match Russia"
        );
        // Short 2-letter code "it" must NOT match "United States — #59"
        assert!(
            !fuzzy_search_profiles(&profiles, "it").matches.iter().any(|m| m.profile.name == "United States — #59"),
            "short code 'it' must not false-match United States"
        );
        // Short 2-letter code "la" must NOT match "Poland — #53"
        assert!(
            !fuzzy_search_profiles(&profiles, "la").matches.iter().any(|m| m.profile.name == "Poland — #53"),
            "short code 'la' must not false-match Poland"
        );
        // Short 2-letter code "es" must NOT match "United States — #59"
        assert!(
            !fuzzy_search_profiles(&profiles, "es").matches.iter().any(|m| m.profile.name == "United States — #59"),
            "short code 'es' must not false-match United States"
        );
    }

    #[test]
    fn test_smart_connect_selects_lowest_positive_latency() {
        let profiles = vec![
            make_profile("Dead Node", "1.1.1.1", "vless://a@1.1.1.1:443#Dead", Some(-1)),
            make_profile("Slow Node", "2.2.2.2", "vless://a@2.2.2.2:443#Slow", Some(140)),
            make_profile("Best Node", "3.3.3.3", "vless://a@3.3.3.3:443#Best", Some(28)),
            make_profile("Unpinged", "4.4.4.4", "vless://a@4.4.4.4:443#None", None),
        ];

        let selected = select_smart_connect_profile(&profiles).expect("smart connect profile");
        assert_eq!(selected.name, "Best Node");
    }

    #[test]
    fn test_apply_routing_presets_preserves_tun_and_proxy_switches() {
        let mut settings = AppSettings {
            is_tun_enabled: true,
            is_system_proxy_enabled: false,
            ..Default::default()
        };

        apply_routing_preset(&mut settings, RoutingPreset::AllExceptRu);
        assert!(settings.is_tun_enabled);
        assert!(!settings.is_system_proxy_enabled);
        assert!(!settings.split_tunneling.enabled);
        assert!(settings.routing_rules.iter().any(|r| r.value == "ru"));

        apply_routing_preset(&mut settings, RoutingPreset::AllTraffic);
        assert!(!settings.split_tunneling.enabled);
        assert!(!settings.routing_rules.iter().any(|r| r.value == "ru"));

        apply_routing_preset(&mut settings, RoutingPreset::SelectedServicesOnly);
        assert!(settings.split_tunneling.enabled);
        assert_eq!(settings.split_tunneling.mode, SplitTunnelMode::ProxySelected);
        assert!(!settings.split_tunneling.apps.is_empty());
        assert!(settings.is_tun_enabled);
        assert!(!settings.is_system_proxy_enabled);
    }
}
