//! BusterVPN Core library: data models, link parsers, config builders, and subscriptions.

pub mod assets;
pub mod config;
pub mod country;
pub mod models;
pub mod parsing;
pub mod search;
#[cfg(feature = "client-services")]
pub mod services;

pub use config::*;
pub use country::{
    backfill_profile_country_code, brand_match_score, country_from_flag_emoji,
    find_country_by_iso2, infer_country_code, infer_country_code_from_parts,
    matching_countries_for_token, normalize_search_text, CountryEntry, RelayBrandEntry, COUNTRIES,
    RELAY_BRANDS,
};
pub use models::{
    enums::*, hysteria2::Hysteria2ClientConfig, profile::*, routing::*, settings::*,
    subscription::*, xray::*, ConfigurationError,
};
pub use parsing::{
    encoding::*, hysteria2::parse_hysteria2, shadowsocks::*, trojan::*, validation::*, vless::*,
    vmess::*, looks_like_share_link, parse_batch, parse_share_link, LinkParseError,
};
pub use search::*;
#[cfg(feature = "client-services")]
pub use services::*;
