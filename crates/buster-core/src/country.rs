//! Canonical ISO-3166-1 country catalog (plus `eu`, `un`, `xk`), RU/EN/city aliases,
//! flag-emoji decoding, and word-boundary-safe inference shared by parsing, backfill, and search.

use std::collections::HashMap;
use std::sync::OnceLock;

use crate::models::ServerProfile;

/// Canonical metadata for a country or territory matching `assets/flags/<iso2>.png`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct CountryEntry {
    pub iso2: &'static str,
    pub iso3: &'static str,
    pub flag_emoji: &'static str,
    pub en_name: &'static str,
    pub ru_name: &'static str,
    /// Lowercase normalized (`ё` -> `е`, Latin accents folded) aliases, RU stems, and city hubs.
    pub aliases: &'static [&'static str],
}

/// Non-country branded relay/service aliases recognized by search (never mapped to a fake country).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct RelayBrandEntry {
    pub id: &'static str,
    pub triggers: &'static [&'static str],
    pub match_terms: &'static [&'static str],
}

pub const RELAY_BRANDS: &[RelayBrandEntry] = &[
    RelayBrandEntry {
        id: "vk",
        triggers: &["vk", "vk cloud", "vkcloud", "вк", "вконтакте", "vkontakte", "vkvideo", "vkuser", "vk.com", "vk.me", "mail.ru", "mailru"],
        match_terms: &["vk", "vk cloud", "vkcloud", "вк", "вконтакте", "vkontakte", "vkvideo", "vkuser", "vk.com", "vk.me", "mail.ru", "mailru"],
    },
    RelayBrandEntry {
        id: "yandex",
        triggers: &["yandex", "яндекс", "ya.ru"],
        match_terms: &["yandex", "яндекс", "ya.ru", "yastatic"],
    },
    RelayBrandEntry {
        id: "cloudflare",
        triggers: &["cloudflare", "клаудфлер", "cf", "warp"],
        match_terms: &["cloudflare", "cf-warp", "warp"],
    },
    RelayBrandEntry {
        id: "hetzner",
        triggers: &["hetzner", "хетцнер"],
        match_terms: &["hetzner"],
    },
    RelayBrandEntry {
        id: "oracle",
        triggers: &["oracle", "оракл", "oci"],
        match_terms: &["oracle", "oci"],
    },
    RelayBrandEntry {
        id: "aws",
        triggers: &["aws", "amazon", "амазон"],
        match_terms: &["aws", "amazon", "ec2", "cloudfront"],
    },
    RelayBrandEntry {
        id: "digitalocean",
        triggers: &["digitalocean", "do"],
        match_terms: &["digitalocean"],
    },
    RelayBrandEntry {
        id: "ovh",
        triggers: &["ovh", "ovhcloud"],
        match_terms: &["ovh", "ovhcloud"],
    },
    RelayBrandEntry {
        id: "vultr",
        triggers: &["vultr"],
        match_terms: &["vultr"],
    },
    RelayBrandEntry {
        id: "googlecloud",
        triggers: &["gcp", "googlecloud", "google cloud"],
        match_terms: &["gcp", "googlecloud", "google cloud"],
    },
    RelayBrandEntry {
        id: "azure",
        triggers: &["azure", "азур"],
        match_terms: &["azure"],
    },
    RelayBrandEntry {
        id: "scaleway",
        triggers: &["scaleway"],
        match_terms: &["scaleway"],
    },
    RelayBrandEntry {
        id: "akamai",
        triggers: &["akamai", "linode"],
        match_terms: &["akamai", "linode"],
    },
    RelayBrandEntry {
        id: "fastly",
        triggers: &["fastly"],
        match_terms: &["fastly"],
    },
];

/// Full 252-entry catalog matching every PNG in `assets/flags/`.
pub const COUNTRIES: &[CountryEntry] = &[
    CountryEntry { iso2: "ad", iso3: "and", flag_emoji: "🇦🇩", en_name: "Andorra", ru_name: "Андорра", aliases: &["андорр", "andorra"] },
    CountryEntry { iso2: "ae", iso3: "are", flag_emoji: "🇦🇪", en_name: "United Arab Emirates", ru_name: "ОАЭ", aliases: &["uae", "emirates", "dubai", "abu dhabi", "оаэ", "эмират", "дубай", "абу-даби", "абу даби"] },
    CountryEntry { iso2: "af", iso3: "afg", flag_emoji: "🇦🇫", en_name: "Afghanistan", ru_name: "Афганистан", aliases: &["афган", "kabul", "кабул"] },
    CountryEntry { iso2: "ag", iso3: "atg", flag_emoji: "🇦🇬", en_name: "Antigua and Barbuda", ru_name: "Антигуа и Барбуда", aliases: &["антигуа", "барбуда", "antigua", "barbuda"] },
    CountryEntry { iso2: "ai", iso3: "aia", flag_emoji: "🇦🇮", en_name: "Anguilla", ru_name: "Ангилья", aliases: &["ангиль"] },
    CountryEntry { iso2: "al", iso3: "alb", flag_emoji: "🇦🇱", en_name: "Albania", ru_name: "Албания", aliases: &["албан", "tirana", "тирана", "shqiperia"] },
    CountryEntry { iso2: "am", iso3: "arm", flag_emoji: "🇦🇲", en_name: "Armenia", ru_name: "Армения", aliases: &["армен", "yerevan", "erevan", "ереван", "hayastan"] },
    CountryEntry { iso2: "ao", iso3: "ago", flag_emoji: "🇦🇴", en_name: "Angola", ru_name: "Ангола", aliases: &["ангол", "luanda", "луанда"] },
    CountryEntry { iso2: "aq", iso3: "ata", flag_emoji: "🇦🇶", en_name: "Antarctica", ru_name: "Антарктида", aliases: &["антарктид", "antarctic"] },
    CountryEntry { iso2: "ar", iso3: "arg", flag_emoji: "🇦🇷", en_name: "Argentina", ru_name: "Аргентина", aliases: &["аргентин", "buenos aires", "буэнос-айрес", "буэнос айрес"] },
    CountryEntry { iso2: "as", iso3: "asm", flag_emoji: "🇦🇸", en_name: "American Samoa", ru_name: "Американское Самоа", aliases: &["американское самоа"] },
    CountryEntry { iso2: "at", iso3: "aut", flag_emoji: "🇦🇹", en_name: "Austria", ru_name: "Австрия", aliases: &["австри", "vienna", "wien", "osterreich", "вена"] },
    CountryEntry { iso2: "au", iso3: "aus", flag_emoji: "🇦🇺", en_name: "Australia", ru_name: "Австралия", aliases: &["австрал", "sydney", "melbourne", "brisbane", "perth", "сидней", "мельбурн", "брисбен", "перт"] },
    CountryEntry { iso2: "aw", iso3: "abw", flag_emoji: "🇦🇼", en_name: "Aruba", ru_name: "Аруба", aliases: &["аруб"] },
    CountryEntry { iso2: "ax", iso3: "ala", flag_emoji: "🇦🇽", en_name: "Aland Islands", ru_name: "Аландские острова", aliases: &["aland", "аланд"] },
    CountryEntry { iso2: "az", iso3: "aze", flag_emoji: "🇦🇿", en_name: "Azerbaijan", ru_name: "Азербайджан", aliases: &["азербайджан", "baku", "баку"] },
    CountryEntry { iso2: "ba", iso3: "bih", flag_emoji: "🇧🇦", en_name: "Bosnia and Herzegovina", ru_name: "Босния и Герцеговина", aliases: &["босни", "герцеговин", "bosnia", "herzegovina", "sarajevo", "сараево"] },
    CountryEntry { iso2: "bb", iso3: "brb", flag_emoji: "🇧🇧", en_name: "Barbados", ru_name: "Барбадос", aliases: &["барбадос"] },
    CountryEntry { iso2: "bd", iso3: "bgd", flag_emoji: "🇧🇩", en_name: "Bangladesh", ru_name: "Бангладеш", aliases: &["бангладеш", "dhaka", "дакка"] },
    CountryEntry { iso2: "be", iso3: "bel", flag_emoji: "🇧🇪", en_name: "Belgium", ru_name: "Бельгия", aliases: &["бельг", "brussels", "bruxelles", "antwerp", "брюссель", "антверпен", "belgie"] },
    CountryEntry { iso2: "bf", iso3: "bfa", flag_emoji: "🇧🇫", en_name: "Burkina Faso", ru_name: "Буркина-Фасо", aliases: &["буркина"] },
    CountryEntry { iso2: "bg", iso3: "bgr", flag_emoji: "🇧🇬", en_name: "Bulgaria", ru_name: "Болгария", aliases: &["болгар", "sofia", "софия", "varna", "варна"] },
    CountryEntry { iso2: "bh", iso3: "bhr", flag_emoji: "🇧🇭", en_name: "Bahrain", ru_name: "Бахрейн", aliases: &["бахрейн", "manama", "манама"] },
    CountryEntry { iso2: "bi", iso3: "bdi", flag_emoji: "🇧🇮", en_name: "Burundi", ru_name: "Бурунди", aliases: &["бурунди"] },
    CountryEntry { iso2: "bj", iso3: "ben", flag_emoji: "🇧🇯", en_name: "Benin", ru_name: "Бенин", aliases: &["бенин"] },
    CountryEntry { iso2: "bl", iso3: "blm", flag_emoji: "🇧🇱", en_name: "Saint Barthelemy", ru_name: "Сен-Бартелеми", aliases: &["сен-бартелеми", "barthelemy"] },
    CountryEntry { iso2: "bm", iso3: "bmu", flag_emoji: "🇧🇲", en_name: "Bermuda", ru_name: "Бермудские острова", aliases: &["бермуд"] },
    CountryEntry { iso2: "bn", iso3: "brn", flag_emoji: "🇧🇳", en_name: "Brunei", ru_name: "Бруней", aliases: &["бруней"] },
    CountryEntry { iso2: "bo", iso3: "bol", flag_emoji: "🇧🇴", en_name: "Bolivia", ru_name: "Боливия", aliases: &["болив"] },
    CountryEntry { iso2: "bq", iso3: "bes", flag_emoji: "🇧🇶", en_name: "Caribbean Netherlands", ru_name: "Бонэйр, Синт-Эстатиус и Саба", aliases: &["bonaire", "бонэйр"] },
    CountryEntry { iso2: "br", iso3: "bra", flag_emoji: "🇧🇷", en_name: "Brazil", ru_name: "Бразилия", aliases: &["бразил", "brasil", "sao paulo", "rio de janeiro", "сан-паулу", "сан паулу", "рио"] },
    CountryEntry { iso2: "bs", iso3: "bhs", flag_emoji: "🇧🇸", en_name: "Bahamas", ru_name: "Багамские острова", aliases: &["багам", "nassau", "нассау"] },
    CountryEntry { iso2: "bt", iso3: "btn", flag_emoji: "🇧🇹", en_name: "Bhutan", ru_name: "Бутан", aliases: &["бутан"] },
    CountryEntry { iso2: "bv", iso3: "bvt", flag_emoji: "🇧🇻", en_name: "Bouvet Island", ru_name: "Остров Буве", aliases: &["буве"] },
    CountryEntry { iso2: "bw", iso3: "bwa", flag_emoji: "🇧🇼", en_name: "Botswana", ru_name: "Ботсвана", aliases: &["ботсван"] },
    CountryEntry { iso2: "by", iso3: "blr", flag_emoji: "🇧🇾", en_name: "Belarus", ru_name: "Беларусь", aliases: &["беларус", "белорус", "belarus", "minsk", "минск"] },
    CountryEntry { iso2: "bz", iso3: "blz", flag_emoji: "🇧🇿", en_name: "Belize", ru_name: "Белиз", aliases: &["белиз"] },
    CountryEntry { iso2: "ca", iso3: "can", flag_emoji: "🇨🇦", en_name: "Canada", ru_name: "Канада", aliases: &["канад", "toronto", "montreal", "vancouver", "calgary", "ottawa", "торонто", "монреаль", "ванкувер", "калгари", "оттава"] },
    CountryEntry { iso2: "cc", iso3: "cck", flag_emoji: "🇨🇨", en_name: "Cocos Islands", ru_name: "Кокосовые острова", aliases: &["кокосовые острова"] },
    CountryEntry { iso2: "cd", iso3: "cod", flag_emoji: "🇨🇩", en_name: "Democratic Republic of the Congo", ru_name: "ДР Конго", aliases: &["dr congo", "конго", "kinshasa"] },
    CountryEntry { iso2: "cf", iso3: "caf", flag_emoji: "🇨🇫", en_name: "Central African Republic", ru_name: "ЦАР", aliases: &["цар"] },
    CountryEntry { iso2: "cg", iso3: "cog", flag_emoji: "🇨🇬", en_name: "Republic of the Congo", ru_name: "Конго", aliases: &["brazzaville", "браззавиль"] },
    CountryEntry { iso2: "ch", iso3: "che", flag_emoji: "🇨🇭", en_name: "Switzerland", ru_name: "Швейцария", aliases: &["швейцар", "schweiz", "suisse", "svizzera", "zurich", "geneva", "basel", "bern", "lausanne", "цюрих", "женева", "базель", "берн", "лозанна"] },
    CountryEntry { iso2: "ci", iso3: "civ", flag_emoji: "🇨🇮", en_name: "Ivory Coast", ru_name: "Кот-д'Ивуар", aliases: &["cote divoire", "кот-д'ивуар", "ивуар"] },
    CountryEntry { iso2: "ck", iso3: "cok", flag_emoji: "🇨🇰", en_name: "Cook Islands", ru_name: "Острова Кука", aliases: &["острова кука"] },
    CountryEntry { iso2: "cl", iso3: "chl", flag_emoji: "🇨🇱", en_name: "Chile", ru_name: "Чили", aliases: &["чили", "santiago", "сантьяго"] },
    CountryEntry { iso2: "cm", iso3: "cmr", flag_emoji: "🇨🇲", en_name: "Cameroon", ru_name: "Камерун", aliases: &["камерун"] },
    CountryEntry { iso2: "cn", iso3: "chn", flag_emoji: "🇨🇳", en_name: "China", ru_name: "Китай", aliases: &["китай", "кита", "beijing", "shanghai", "shenzhen", "guangzhou", "пекин", "шанхай", "шэньчжэнь", "гуанчжоу", "prc"] },
    CountryEntry { iso2: "co", iso3: "col", flag_emoji: "🇨🇴", en_name: "Colombia", ru_name: "Колумбия", aliases: &["колумб", "bogota", "богота"] },
    CountryEntry { iso2: "cr", iso3: "cri", flag_emoji: "🇨🇷", en_name: "Costa Rica", ru_name: "Коста-Рика", aliases: &["коста-рика", "коста рика", "san jose"] },
    CountryEntry { iso2: "cu", iso3: "cub", flag_emoji: "🇨🇺", en_name: "Cuba", ru_name: "Куба", aliases: &["куба", "havana", "гавана"] },
    CountryEntry { iso2: "cv", iso3: "cpv", flag_emoji: "🇨🇻", en_name: "Cabo Verde", ru_name: "Кабо-Верде", aliases: &["cape verde", "кабо-верде"] },
    CountryEntry { iso2: "cw", iso3: "cuw", flag_emoji: "🇨🇼", en_name: "Curacao", ru_name: "Кюрасао", aliases: &["кюрасао"] },
    CountryEntry { iso2: "cx", iso3: "cxr", flag_emoji: "🇨🇽", en_name: "Christmas Island", ru_name: "Остров Рождества", aliases: &["остров рождества"] },
    CountryEntry { iso2: "cy", iso3: "cyp", flag_emoji: "🇨🇾", en_name: "Cyprus", ru_name: "Кипр", aliases: &["кипр", "limassol", "nicosia", "larnaca", "лимассол", "никосия", "ларнака"] },
    CountryEntry { iso2: "cz", iso3: "cze", flag_emoji: "🇨🇿", en_name: "Czechia", ru_name: "Чехия", aliases: &["czech republic", "czech", "чехи", "чешск", "prague", "praha", "прага"] },
    CountryEntry { iso2: "de", iso3: "deu", flag_emoji: "🇩🇪", en_name: "Germany", ru_name: "Германия", aliases: &["герман", "немец", "немц", "deutschland", "frankfurt", "berlin", "munich", "hamburg", "dusseldorf", "nuremberg", "falkenstein", "франкфурт", "берлин", "мюнхен", "гамбург", "дюссельдорф", "нюрнберг", "фалькенштайн"] },
    CountryEntry { iso2: "dj", iso3: "dji", flag_emoji: "🇩🇯", en_name: "Djibouti", ru_name: "Джибути", aliases: &["джибути"] },
    CountryEntry { iso2: "dk", iso3: "dnk", flag_emoji: "🇩🇰", en_name: "Denmark", ru_name: "Дания", aliases: &["дания", "дани", "датск", "danmark", "copenhagen", "копенгаген"] },
    CountryEntry { iso2: "dm", iso3: "dma", flag_emoji: "🇩🇲", en_name: "Dominica", ru_name: "Доминика", aliases: &["доминик"] },
    CountryEntry { iso2: "do", iso3: "dom", flag_emoji: "🇩🇴", en_name: "Dominican Republic", ru_name: "Доминиканская Республика", aliases: &["доминикан", "santo domingo"] },
    CountryEntry { iso2: "dz", iso3: "dza", flag_emoji: "🇩🇿", en_name: "Algeria", ru_name: "Алжир", aliases: &["алжир", "algiers"] },
    CountryEntry { iso2: "ec", iso3: "ecu", flag_emoji: "🇪🇨", en_name: "Ecuador", ru_name: "Эквадор", aliases: &["эквадор", "quito"] },
    CountryEntry { iso2: "ee", iso3: "est", flag_emoji: "🇪🇪", en_name: "Estonia", ru_name: "Эстония", aliases: &["эстон", "tallinn", "таллин", "таллинн", "eesti"] },
    CountryEntry { iso2: "eg", iso3: "egy", flag_emoji: "🇪🇬", en_name: "Egypt", ru_name: "Египет", aliases: &["египет", "египт", "cairo", "каир"] },
    CountryEntry { iso2: "eh", iso3: "esh", flag_emoji: "🇪🇭", en_name: "Western Sahara", ru_name: "Западная Сахара", aliases: &["западная сахара"] },
    CountryEntry { iso2: "er", iso3: "eri", flag_emoji: "🇪🇷", en_name: "Eritrea", ru_name: "Эритрея", aliases: &["эритре"] },
    CountryEntry { iso2: "es", iso3: "esp", flag_emoji: "🇪🇸", en_name: "Spain", ru_name: "Испания", aliases: &["испан", "espana", "madrid", "barcelona", "valencia", "malaga", "seville", "мадрид", "барселона", "валенсия", "малага", "севилья"] },
    CountryEntry { iso2: "et", iso3: "eth", flag_emoji: "🇪🇹", en_name: "Ethiopia", ru_name: "Эфиопия", aliases: &["эфиоп", "addis ababa"] },
    CountryEntry { iso2: "eu", iso3: "eur", flag_emoji: "🇪🇺", en_name: "European Union", ru_name: "Европа", aliases: &["europe", "европ", "евросоюз"] },
    CountryEntry { iso2: "fi", iso3: "fin", flag_emoji: "🇫🇮", en_name: "Finland", ru_name: "Финляндия", aliases: &["финлян", "финск", "suomi", "helsinki", "espoo", "tampere", "turku", "хельсинки", "эспоо", "тампере", "турку"] },
    CountryEntry { iso2: "fj", iso3: "fji", flag_emoji: "🇫🇯", en_name: "Fiji", ru_name: "Фиджи", aliases: &["фиджи"] },
    CountryEntry { iso2: "fk", iso3: "flk", flag_emoji: "🇫🇰", en_name: "Falkland Islands", ru_name: "Фолклендские острова", aliases: &["фолкленд"] },
    CountryEntry { iso2: "fm", iso3: "fsm", flag_emoji: "🇫🇲", en_name: "Micronesia", ru_name: "Микронезия", aliases: &["микронез"] },
    CountryEntry { iso2: "fo", iso3: "fro", flag_emoji: "🇫🇴", en_name: "Faroe Islands", ru_name: "Фарерские острова", aliases: &["фарер"] },
    CountryEntry { iso2: "fr", iso3: "fra", flag_emoji: "🇫🇷", en_name: "France", ru_name: "Франция", aliases: &["франц", "paris", "marseille", "lyon", "strasbourg", "gravelines", "roubaix", "париж", "марсель", "лион", "страсбург"] },
    CountryEntry { iso2: "ga", iso3: "gab", flag_emoji: "🇬🇦", en_name: "Gabon", ru_name: "Габон", aliases: &["габон"] },
    CountryEntry { iso2: "gb", iso3: "gbr", flag_emoji: "🇬🇧", en_name: "United Kingdom", ru_name: "Великобритания", aliases: &["uk", "britain", "great britain", "england", "scotland", "wales", "london", "manchester", "edinburgh", "великобритан", "британ", "англи", "английск", "лондон", "манчестер", "эдинбург", "шотланди"] },
    CountryEntry { iso2: "gd", iso3: "grd", flag_emoji: "🇬🇩", en_name: "Grenada", ru_name: "Гренада", aliases: &["гренад"] },
    CountryEntry { iso2: "ge", iso3: "geo", flag_emoji: "🇬🇪", en_name: "Georgia", ru_name: "Грузия", aliases: &["груз", "tbilisi", "batumi", "тбилиси", "батуми", "sakartvelo"] },
    CountryEntry { iso2: "gf", iso3: "guf", flag_emoji: "🇬🇫", en_name: "French Guiana", ru_name: "Французская Гвиана", aliases: &["гвиана"] },
    CountryEntry { iso2: "gg", iso3: "ggy", flag_emoji: "🇬🇬", en_name: "Guernsey", ru_name: "Гернси", aliases: &["гернси"] },
    CountryEntry { iso2: "gh", iso3: "gha", flag_emoji: "🇬🇭", en_name: "Ghana", ru_name: "Гана", aliases: &["гана", "accra"] },
    CountryEntry { iso2: "gi", iso3: "gib", flag_emoji: "🇬🇮", en_name: "Gibraltar", ru_name: "Гибралтар", aliases: &["гибралтар"] },
    CountryEntry { iso2: "gl", iso3: "grl", flag_emoji: "🇬🇱", en_name: "Greenland", ru_name: "Гренландия", aliases: &["гренланд"] },
    CountryEntry { iso2: "gm", iso3: "gmb", flag_emoji: "🇬🇲", en_name: "Gambia", ru_name: "Гамбия", aliases: &["гамби"] },
    CountryEntry { iso2: "gn", iso3: "gin", flag_emoji: "🇬🇳", en_name: "Guinea", ru_name: "Гвинея", aliases: &["гвине"] },
    CountryEntry { iso2: "gp", iso3: "glp", flag_emoji: "🇬🇵", en_name: "Guadeloupe", ru_name: "Гваделупа", aliases: &["гваделуп"] },
    CountryEntry { iso2: "gq", iso3: "gnq", flag_emoji: "🇬🇶", en_name: "Equatorial Guinea", ru_name: "Экваториальная Гвинея", aliases: &["экваториальная гвинея"] },
    CountryEntry { iso2: "gr", iso3: "grc", flag_emoji: "🇬🇷", en_name: "Greece", ru_name: "Греция", aliases: &["греци", "греч", "hellas", "athens", "thessaloniki", "афины", "салоники"] },
    CountryEntry { iso2: "gs", iso3: "sgs", flag_emoji: "🇬🇸", en_name: "South Georgia", ru_name: "Южная Георгия", aliases: &["южная георгия"] },
    CountryEntry { iso2: "gt", iso3: "gtm", flag_emoji: "🇬🇹", en_name: "Guatemala", ru_name: "Гватемала", aliases: &["гватемал"] },
    CountryEntry { iso2: "gu", iso3: "gum", flag_emoji: "🇬🇺", en_name: "Guam", ru_name: "Гуам", aliases: &["гуам"] },
    CountryEntry { iso2: "gw", iso3: "gnb", flag_emoji: "🇬🇼", en_name: "Guinea-Bissau", ru_name: "Гвинея-Бисау", aliases: &["бисау"] },
    CountryEntry { iso2: "gy", iso3: "guy", flag_emoji: "🇬🇾", en_name: "Guyana", ru_name: "Гайана", aliases: &["гайана"] },
    CountryEntry { iso2: "hk", iso3: "hkg", flag_emoji: "🇭🇰", en_name: "Hong Kong", ru_name: "Гонконг", aliases: &["гонконг", "hongkong"] },
    CountryEntry { iso2: "hm", iso3: "hmd", flag_emoji: "🇭🇲", en_name: "Heard and McDonald Islands", ru_name: "Острова Херд и Макдональд", aliases: &["херд"] },
    CountryEntry { iso2: "hn", iso3: "hnd", flag_emoji: "🇭🇳", en_name: "Honduras", ru_name: "Гондурас", aliases: &["гондурас"] },
    CountryEntry { iso2: "hr", iso3: "hrv", flag_emoji: "🇭🇷", en_name: "Croatia", ru_name: "Хорватия", aliases: &["хорват", "hrvatska", "zagreb", "загреб"] },
    CountryEntry { iso2: "ht", iso3: "hti", flag_emoji: "🇭🇹", en_name: "Haiti", ru_name: "Гаити", aliases: &["гаити"] },
    CountryEntry { iso2: "hu", iso3: "hun", flag_emoji: "🇭🇺", en_name: "Hungary", ru_name: "Венгрия", aliases: &["венгр", "magyar", "budapest", "будапешт"] },
    CountryEntry { iso2: "id", iso3: "idn", flag_emoji: "🇮🇩", en_name: "Indonesia", ru_name: "Индонезия", aliases: &["индонез", "jakarta", "bali", "джакарта", "бали"] },
    CountryEntry { iso2: "ie", iso3: "irl", flag_emoji: "🇮🇪", en_name: "Ireland", ru_name: "Ирландия", aliases: &["ирланд", "dublin", "дублин", "eire"] },
    CountryEntry { iso2: "il", iso3: "isr", flag_emoji: "🇮🇱", en_name: "Israel", ru_name: "Израиль", aliases: &["израил", "tel aviv", "jerusalem", "тель-авив", "тель авив", "иерусалим"] },
    CountryEntry { iso2: "im", iso3: "imn", flag_emoji: "🇮🇲", en_name: "Isle of Man", ru_name: "Остров Мэн", aliases: &["остров мэн"] },
    CountryEntry { iso2: "in", iso3: "ind", flag_emoji: "🇮🇳", en_name: "India", ru_name: "Индия", aliases: &["индия", "инди", "индийск", "mumbai", "delhi", "bangalore", "chennai", "hyderabad", "мумбаи", "дели", "бангалор"] },
    CountryEntry { iso2: "io", iso3: "iot", flag_emoji: "🇮🇴", en_name: "British Indian Ocean Territory", ru_name: "Британская территория в Индийском океане", aliases: &[] },
    CountryEntry { iso2: "iq", iso3: "irq", flag_emoji: "🇮🇶", en_name: "Iraq", ru_name: "Ирак", aliases: &["ирак", "baghdad", "багдад"] },
    CountryEntry { iso2: "ir", iso3: "irn", flag_emoji: "🇮🇷", en_name: "Iran", ru_name: "Иран", aliases: &["иран", "tehran", "тегеран"] },
    CountryEntry { iso2: "is", iso3: "isl", flag_emoji: "🇮🇸", en_name: "Iceland", ru_name: "Исландия", aliases: &["исланд", "reykjavik", "рейкьявик"] },
    CountryEntry { iso2: "it", iso3: "ita", flag_emoji: "🇮🇹", en_name: "Italy", ru_name: "Италия", aliases: &["итал", "italia", "rome", "roma", "milan", "milano", "turin", "naples", "рим", "милан", "турин", "неаполь"] },
    CountryEntry { iso2: "je", iso3: "jey", flag_emoji: "🇯🇪", en_name: "Jersey", ru_name: "Джерси", aliases: &["джерси"] },
    CountryEntry { iso2: "jm", iso3: "jam", flag_emoji: "🇯🇲", en_name: "Jamaica", ru_name: "Ямайка", aliases: &["ямайк", "kingston"] },
    CountryEntry { iso2: "jo", iso3: "jor", flag_emoji: "🇯🇴", en_name: "Jordan", ru_name: "Иордания", aliases: &["иордан", "amman", "амман"] },
    CountryEntry { iso2: "jp", iso3: "jpn", flag_emoji: "🇯🇵", en_name: "Japan", ru_name: "Япония", aliases: &["япон", "tokyo", "osaka", "yokohama", "nagoya", "токио", "осака", "иокогама", "nippon"] },
    CountryEntry { iso2: "ke", iso3: "ken", flag_emoji: "🇰🇪", en_name: "Kenya", ru_name: "Кения", aliases: &["кения", "кени", "nairobi", "найроби"] },
    CountryEntry { iso2: "kg", iso3: "kgz", flag_emoji: "🇰🇬", en_name: "Kyrgyzstan", ru_name: "Киргизия", aliases: &["кыргызстан", "киргиз", "bishkek", "бишкек"] },
    CountryEntry { iso2: "kh", iso3: "khm", flag_emoji: "🇰🇭", en_name: "Cambodia", ru_name: "Камбоджа", aliases: &["камбодж", "phnom penh", "пномпень"] },
    CountryEntry { iso2: "ki", iso3: "kir", flag_emoji: "🇰🇮", en_name: "Kiribati", ru_name: "Кирибати", aliases: &["кирибат"] },
    CountryEntry { iso2: "km", iso3: "com", flag_emoji: "🇰🇲", en_name: "Comoros", ru_name: "Коморы", aliases: &["комор"] },
    CountryEntry { iso2: "kn", iso3: "kna", flag_emoji: "🇰🇳", en_name: "Saint Kitts and Nevis", ru_name: "Сент-Китс и Невис", aliases: &["сент-китс"] },
    CountryEntry { iso2: "kp", iso3: "prk", flag_emoji: "🇰🇵", en_name: "North Korea", ru_name: "КНДР", aliases: &["кндр", "северная корея", "pyongyang"] },
    CountryEntry { iso2: "kr", iso3: "kor", flag_emoji: "🇰🇷", en_name: "South Korea", ru_name: "Южная Корея", aliases: &["republic of korea", "korea", "корея", "коре", "южная корея", "seoul", "busan", "incheon", "сеул", "пусан"] },
    CountryEntry { iso2: "kw", iso3: "kwt", flag_emoji: "🇰🇼", en_name: "Kuwait", ru_name: "Кувейт", aliases: &["кувейт"] },
    CountryEntry { iso2: "ky", iso3: "cym", flag_emoji: "🇰🇾", en_name: "Cayman Islands", ru_name: "Каймановы острова", aliases: &["кайман"] },
    CountryEntry { iso2: "kz", iso3: "kaz", flag_emoji: "🇰🇿", en_name: "Kazakhstan", ru_name: "Казахстан", aliases: &["казах", "almaty", "astana", "алматы", "алма-ата", "астана", "нур-султан"] },
    CountryEntry { iso2: "la", iso3: "lao", flag_emoji: "🇱🇦", en_name: "Laos", ru_name: "Лаос", aliases: &["лаос", "vientiane"] },
    CountryEntry { iso2: "lb", iso3: "lbn", flag_emoji: "🇱🇧", en_name: "Lebanon", ru_name: "Ливан", aliases: &["ливан", "beirut", "бейрут"] },
    CountryEntry { iso2: "lc", iso3: "lca", flag_emoji: "🇱🇨", en_name: "Saint Lucia", ru_name: "Сент-Люсия", aliases: &["сент-люсия"] },
    CountryEntry { iso2: "li", iso3: "lie", flag_emoji: "🇱🇮", en_name: "Liechtenstein", ru_name: "Лихтенштейн", aliases: &["лихтенштейн"] },
    CountryEntry { iso2: "lk", iso3: "lka", flag_emoji: "🇱🇰", en_name: "Sri Lanka", ru_name: "Шри-Ланка", aliases: &["шри-ланка", "шри ланка", "colombo", "коломбо"] },
    CountryEntry { iso2: "lr", iso3: "lbr", flag_emoji: "🇱🇷", en_name: "Liberia", ru_name: "Либерия", aliases: &["либер"] },
    CountryEntry { iso2: "ls", iso3: "lso", flag_emoji: "🇱🇸", en_name: "Lesotho", ru_name: "Лесото", aliases: &["лесото"] },
    CountryEntry { iso2: "lt", iso3: "ltu", flag_emoji: "🇱🇹", en_name: "Lithuania", ru_name: "Литва", aliases: &["литв", "литов", "lietuva", "vilnius", "kaunas", "вильнюс", "каунас"] },
    CountryEntry { iso2: "lu", iso3: "lux", flag_emoji: "🇱🇺", en_name: "Luxembourg", ru_name: "Люксембург", aliases: &["люксембург"] },
    CountryEntry { iso2: "lv", iso3: "lva", flag_emoji: "🇱🇻", en_name: "Latvia", ru_name: "Латвия", aliases: &["латв", "latvija", "riga", "рига"] },
    CountryEntry { iso2: "ly", iso3: "lby", flag_emoji: "🇱🇾", en_name: "Libya", ru_name: "Ливия", aliases: &["ливи", "tripoli"] },
    CountryEntry { iso2: "ma", iso3: "mar", flag_emoji: "🇲🇦", en_name: "Morocco", ru_name: "Марокко", aliases: &["марокк", "casablanca", "rabat", "касабланка", "рабат"] },
    CountryEntry { iso2: "mc", iso3: "mco", flag_emoji: "🇲🇨", en_name: "Monaco", ru_name: "Монако", aliases: &["монак"] },
    CountryEntry { iso2: "md", iso3: "mda", flag_emoji: "🇲🇩", en_name: "Moldova", ru_name: "Молдова", aliases: &["молдов", "молдав", "chisinau", "кишинев"] },
    CountryEntry { iso2: "me", iso3: "mne", flag_emoji: "🇲🇪", en_name: "Montenegro", ru_name: "Черногория", aliases: &["черногор", "podgorica", "подгорица", "crna gora"] },
    CountryEntry { iso2: "mf", iso3: "maf", flag_emoji: "🇲🇫", en_name: "Saint Martin", ru_name: "Сен-Мартен", aliases: &["сен-мартен"] },
    CountryEntry { iso2: "mg", iso3: "mdg", flag_emoji: "🇲🇬", en_name: "Madagascar", ru_name: "Мадагаскар", aliases: &["мадагаскар"] },
    CountryEntry { iso2: "mh", iso3: "mhl", flag_emoji: "🇲🇭", en_name: "Marshall Islands", ru_name: "Маршалловы Острова", aliases: &["маршалловы"] },
    CountryEntry { iso2: "mk", iso3: "mkd", flag_emoji: "🇲🇰", en_name: "North Macedonia", ru_name: "Северная Македония", aliases: &["macedonia", "македон", "skopje", "скопье"] },
    CountryEntry { iso2: "ml", iso3: "mli", flag_emoji: "🇲🇱", en_name: "Mali", ru_name: "Мали", aliases: &["мали"] },
    CountryEntry { iso2: "mm", iso3: "mmr", flag_emoji: "🇲🇲", en_name: "Myanmar", ru_name: "Мьянма", aliases: &["burma", "мьянм", "бирма", "yangon"] },
    CountryEntry { iso2: "mn", iso3: "mng", flag_emoji: "🇲🇳", en_name: "Mongolia", ru_name: "Монголия", aliases: &["монгол", "ulaanbaatar", "улан-батор"] },
    CountryEntry { iso2: "mo", iso3: "mac", flag_emoji: "🇲🇴", en_name: "Macau", ru_name: "Макао", aliases: &["macao", "макао"] },
    CountryEntry { iso2: "mp", iso3: "mnp", flag_emoji: "🇲🇵", en_name: "Northern Mariana Islands", ru_name: "Северные Марианские острова", aliases: &["марианские"] },
    CountryEntry { iso2: "mq", iso3: "mtq", flag_emoji: "🇲🇶", en_name: "Martinique", ru_name: "Мартиника", aliases: &["мартиник"] },
    CountryEntry { iso2: "mr", iso3: "mrt", flag_emoji: "🇲🇷", en_name: "Mauritania", ru_name: "Мавритания", aliases: &["мавритан"] },
    CountryEntry { iso2: "ms", iso3: "msr", flag_emoji: "🇲🇸", en_name: "Montserrat", ru_name: "Монтсеррат", aliases: &["монтсеррат"] },
    CountryEntry { iso2: "mt", iso3: "mlt", flag_emoji: "🇲🇹", en_name: "Malta", ru_name: "Мальта", aliases: &["мальт", "valletta", "валлетта"] },
    CountryEntry { iso2: "mu", iso3: "mus", flag_emoji: "🇲🇺", en_name: "Mauritius", ru_name: "Маврикий", aliases: &["маврикий"] },
    CountryEntry { iso2: "mv", iso3: "mdv", flag_emoji: "🇲🇻", en_name: "Maldives", ru_name: "Мальдивы", aliases: &["мальдив"] },
    CountryEntry { iso2: "mw", iso3: "mwi", flag_emoji: "🇲🇼", en_name: "Malawi", ru_name: "Малави", aliases: &["малав"] },
    CountryEntry { iso2: "mx", iso3: "mex", flag_emoji: "🇲🇽", en_name: "Mexico", ru_name: "Мексика", aliases: &["мексик", "mexico city", "мехико", "queretaro", "guadalajara"] },
    CountryEntry { iso2: "my", iso3: "mys", flag_emoji: "🇲🇾", en_name: "Malaysia", ru_name: "Малайзия", aliases: &["малайз", "kuala lumpur", "куала-лумпур", "куала лумпур"] },
    CountryEntry { iso2: "mz", iso3: "moz", flag_emoji: "🇲🇿", en_name: "Mozambique", ru_name: "Мозамбик", aliases: &["мозамбик"] },
    CountryEntry { iso2: "na", iso3: "nam", flag_emoji: "🇳🇦", en_name: "Namibia", ru_name: "Намибия", aliases: &["намиб"] },
    CountryEntry { iso2: "nc", iso3: "ncl", flag_emoji: "🇳🇨", en_name: "New Caledonia", ru_name: "Новая Каледония", aliases: &["каледон"] },
    CountryEntry { iso2: "ne", iso3: "ner", flag_emoji: "🇳🇪", en_name: "Niger", ru_name: "Нигер", aliases: &["нигер"] },
    CountryEntry { iso2: "nf", iso3: "nfk", flag_emoji: "🇳🇫", en_name: "Norfolk Island", ru_name: "Остров Норфолк", aliases: &["норфолк"] },
    CountryEntry { iso2: "ng", iso3: "nga", flag_emoji: "🇳🇬", en_name: "Nigeria", ru_name: "Нигерия", aliases: &["нигер", "lagos", "лагос"] },
    CountryEntry { iso2: "ni", iso3: "nic", flag_emoji: "🇳🇮", en_name: "Nicaragua", ru_name: "Никарагуа", aliases: &["никарагуа"] },
    CountryEntry { iso2: "nl", iso3: "nld", flag_emoji: "🇳🇱", en_name: "Netherlands", ru_name: "Нидерланды", aliases: &["the netherlands", "holland", "nederland", "нидер", "голланд", "голла", "гол", "amsterdam", "rotterdam", "utrecht", "eygelshoven", "амст", "амстердам", "роттердам", "утрехт"] },
    CountryEntry { iso2: "no", iso3: "nor", flag_emoji: "🇳🇴", en_name: "Norway", ru_name: "Норвегия", aliases: &["норвег", "norge", "oslo", "осло", "bergen", "берген"] },
    CountryEntry { iso2: "np", iso3: "npl", flag_emoji: "🇳🇵", en_name: "Nepal", ru_name: "Непал", aliases: &["непал", "kathmandu"] },
    CountryEntry { iso2: "nr", iso3: "nru", flag_emoji: "🇳🇷", en_name: "Nauru", ru_name: "Науру", aliases: &["науру"] },
    CountryEntry { iso2: "nu", iso3: "niu", flag_emoji: "🇳🇺", en_name: "Niue", ru_name: "Ниуэ", aliases: &["ниуэ"] },
    CountryEntry { iso2: "nz", iso3: "nzl", flag_emoji: "🇳🇿", en_name: "New Zealand", ru_name: "Новая Зеландия", aliases: &["новая зеланд", "зеланд", "auckland", "wellington", "окленд", "веллингтон"] },
    CountryEntry { iso2: "om", iso3: "omn", flag_emoji: "🇴🇲", en_name: "Oman", ru_name: "Оман", aliases: &["оман", "muscat", "маскат"] },
    CountryEntry { iso2: "pa", iso3: "pan", flag_emoji: "🇵🇦", en_name: "Panama", ru_name: "Панама", aliases: &["панам"] },
    CountryEntry { iso2: "pe", iso3: "per", flag_emoji: "🇵🇪", en_name: "Peru", ru_name: "Перу", aliases: &["перу", "lima", "лима"] },
    CountryEntry { iso2: "pf", iso3: "pyf", flag_emoji: "🇵🇫", en_name: "French Polynesia", ru_name: "Французская Полинезия", aliases: &["полинез", "tahiti"] },
    CountryEntry { iso2: "pg", iso3: "png", flag_emoji: "🇵🇬", en_name: "Papua New Guinea", ru_name: "Папуа — Новая Гвинея", aliases: &["папуа"] },
    CountryEntry { iso2: "ph", iso3: "phl", flag_emoji: "🇵🇭", en_name: "Philippines", ru_name: "Филиппины", aliases: &["филиппин", "manila", "манила"] },
    CountryEntry { iso2: "pk", iso3: "pak", flag_emoji: "🇵🇰", en_name: "Pakistan", ru_name: "Пакистан", aliases: &["пакистан", "karachi", "lahore", "islamabad", "карачи", "лахор"] },
    CountryEntry { iso2: "pl", iso3: "pol", flag_emoji: "🇵🇱", en_name: "Poland", ru_name: "Польша", aliases: &["польш", "польск", "polska", "warsaw", "warszawa", "krakow", "gdansk", "wroclaw", "варш", "варшава", "краков", "гданьск", "вроцлав"] },
    CountryEntry { iso2: "pm", iso3: "spm", flag_emoji: "🇵🇲", en_name: "Saint Pierre and Miquelon", ru_name: "Сен-Пьер и Микелон", aliases: &["микелон"] },
    CountryEntry { iso2: "pn", iso3: "pcn", flag_emoji: "🇵🇳", en_name: "Pitcairn Islands", ru_name: "Острова Питкэрн", aliases: &["питкэрн"] },
    CountryEntry { iso2: "pr", iso3: "pri", flag_emoji: "🇵🇷", en_name: "Puerto Rico", ru_name: "Пуэрто-Рико", aliases: &["пуэрто-рико", "пуэрто рико"] },
    CountryEntry { iso2: "ps", iso3: "pse", flag_emoji: "🇵🇸", en_name: "Palestine", ru_name: "Палестина", aliases: &["палестин"] },
    CountryEntry { iso2: "pt", iso3: "prt", flag_emoji: "🇵🇹", en_name: "Portugal", ru_name: "Португалия", aliases: &["португ", "lisbon", "lisboa", "porto", "лиссабон", "порту"] },
    CountryEntry { iso2: "pw", iso3: "plw", flag_emoji: "🇵🇼", en_name: "Palau", ru_name: "Палау", aliases: &["палау"] },
    CountryEntry { iso2: "py", iso3: "pry", flag_emoji: "🇵🇾", en_name: "Paraguay", ru_name: "Парагвай", aliases: &["парагвай"] },
    CountryEntry { iso2: "qa", iso3: "qat", flag_emoji: "🇶🇦", en_name: "Qatar", ru_name: "Катар", aliases: &["катар", "doha", "доха"] },
    CountryEntry { iso2: "re", iso3: "reu", flag_emoji: "🇷🇪", en_name: "Reunion", ru_name: "Реюньон", aliases: &["реюньон"] },
    CountryEntry { iso2: "ro", iso3: "rou", flag_emoji: "🇷🇴", en_name: "Romania", ru_name: "Румыния", aliases: &["румын", "romania", "bucharest", "bucuresti", "бухарест", "cluj"] },
    CountryEntry { iso2: "rs", iso3: "srb", flag_emoji: "🇷🇸", en_name: "Serbia", ru_name: "Сербия", aliases: &["серб", "srbija", "belgrade", "beograd", "белград", "novi sad"] },
    CountryEntry { iso2: "ru", iso3: "rus", flag_emoji: "🇷🇺", en_name: "Russia", ru_name: "Россия", aliases: &["росси", "российск", "рф", "russian federation", "moscow", "msk", "москв", "мск", "saint petersburg", "st petersburg", "spb", "санкт-петербург", "санкт петербург", "петербург", "питер", "спб", "novosibirsk", "новосибирск", "ekaterinburg", "екатеринбург", "kazan", "казань", "vladivostok", "владивосток", "krasnodar", "краснодар"] },
    CountryEntry { iso2: "rw", iso3: "rwa", flag_emoji: "🇷🇼", en_name: "Rwanda", ru_name: "Руанда", aliases: &["руанда", "kigali"] },
    CountryEntry { iso2: "sa", iso3: "sau", flag_emoji: "🇸🇦", en_name: "Saudi Arabia", ru_name: "Саудовская Аравия", aliases: &["саудов", "riyadh", "jeddah", "эр-рияд", "джидда"] },
    CountryEntry { iso2: "sb", iso3: "slb", flag_emoji: "🇸🇧", en_name: "Solomon Islands", ru_name: "Соломоновы Острова", aliases: &["соломоновы"] },
    CountryEntry { iso2: "sc", iso3: "syc", flag_emoji: "🇸🇨", en_name: "Seychelles", ru_name: "Сейшельские Острова", aliases: &["сейшел"] },
    CountryEntry { iso2: "sd", iso3: "sdn", flag_emoji: "🇸🇩", en_name: "Sudan", ru_name: "Судан", aliases: &["судан", "khartoum"] },
    CountryEntry { iso2: "se", iso3: "swe", flag_emoji: "🇸🇪", en_name: "Sweden", ru_name: "Швеция", aliases: &["швец", "швед", "sverige", "stockholm", "gothenburg", "malmo", "стокг", "стокгольм", "гетеборг", "мальме"] },
    CountryEntry { iso2: "sg", iso3: "sgp", flag_emoji: "🇸🇬", en_name: "Singapore", ru_name: "Сингапур", aliases: &["синг", "сингапур"] },
    CountryEntry { iso2: "sh", iso3: "shn", flag_emoji: "🇸🇭", en_name: "Saint Helena", ru_name: "Остров Святой Елены", aliases: &["святой елены"] },
    CountryEntry { iso2: "si", iso3: "svn", flag_emoji: "🇸🇮", en_name: "Slovenia", ru_name: "Словения", aliases: &["словен", "ljubljana", "любляна"] },
    CountryEntry { iso2: "sj", iso3: "sjm", flag_emoji: "🇸🇯", en_name: "Svalbard and Jan Mayen", ru_name: "Шпицберген и Ян-Майен", aliases: &["шпицберген"] },
    CountryEntry { iso2: "sk", iso3: "svk", flag_emoji: "🇸🇰", en_name: "Slovakia", ru_name: "Словакия", aliases: &["словак", "bratislava", "братислава"] },
    CountryEntry { iso2: "sl", iso3: "sle", flag_emoji: "🇸🇱", en_name: "Sierra Leone", ru_name: "Сьерра-Леоне", aliases: &["сьерра-леоне"] },
    CountryEntry { iso2: "sm", iso3: "smr", flag_emoji: "🇸🇲", en_name: "San Marino", ru_name: "Сан-Марино", aliases: &["сан-марино"] },
    CountryEntry { iso2: "sn", iso3: "sen", flag_emoji: "🇸🇳", en_name: "Senegal", ru_name: "Сенегал", aliases: &["сенегал", "dakar"] },
    CountryEntry { iso2: "so", iso3: "som", flag_emoji: "🇸🇴", en_name: "Somalia", ru_name: "Сомали", aliases: &["сомали"] },
    CountryEntry { iso2: "sr", iso3: "sur", flag_emoji: "🇸🇷", en_name: "Suriname", ru_name: "Суринам", aliases: &["суринам"] },
    CountryEntry { iso2: "ss", iso3: "ssd", flag_emoji: "🇸🇸", en_name: "South Sudan", ru_name: "Южный Судан", aliases: &["южный судан"] },
    CountryEntry { iso2: "st", iso3: "stp", flag_emoji: "🇸🇹", en_name: "Sao Tome and Principe", ru_name: "Сан-Томе и Принсипи", aliases: &["сан-томе"] },
    CountryEntry { iso2: "sv", iso3: "slv", flag_emoji: "🇸🇻", en_name: "El Salvador", ru_name: "Сальвадор", aliases: &["сальвадор"] },
    CountryEntry { iso2: "sx", iso3: "sxm", flag_emoji: "🇸🇽", en_name: "Sint Maarten", ru_name: "Синт-Мартен", aliases: &["синт-мартен"] },
    CountryEntry { iso2: "sy", iso3: "syr", flag_emoji: "🇸🇾", en_name: "Syria", ru_name: "Сирия", aliases: &["сири", "damascus"] },
    CountryEntry { iso2: "sz", iso3: "swz", flag_emoji: "🇸🇿", en_name: "Eswatini", ru_name: "Эсватини", aliases: &["swaziland", "эсватини"] },
    CountryEntry { iso2: "tc", iso3: "tca", flag_emoji: "🇹🇨", en_name: "Turks and Caicos Islands", ru_name: "Теркс и Кайкос", aliases: &["теркс"] },
    CountryEntry { iso2: "td", iso3: "tcd", flag_emoji: "🇹🇩", en_name: "Chad", ru_name: "Чад", aliases: &["чад"] },
    CountryEntry { iso2: "tf", iso3: "atf", flag_emoji: "🇹🇫", en_name: "French Southern Territories", ru_name: "Французские Южные территории", aliases: &[] },
    CountryEntry { iso2: "tg", iso3: "tgo", flag_emoji: "🇹🇬", en_name: "Togo", ru_name: "Того", aliases: &["того"] },
    CountryEntry { iso2: "th", iso3: "tha", flag_emoji: "🇹🇭", en_name: "Thailand", ru_name: "Таиланд", aliases: &["таиланд", "тайланд", "bangkok", "phuket", "бангкок", "пхукет"] },
    CountryEntry { iso2: "tj", iso3: "tjk", flag_emoji: "🇹🇯", en_name: "Tajikistan", ru_name: "Таджикистан", aliases: &["таджик", "dushanbe", "душанбе"] },
    CountryEntry { iso2: "tk", iso3: "tkl", flag_emoji: "🇹🇰", en_name: "Tokelau", ru_name: "Токелау", aliases: &["токелау"] },
    CountryEntry { iso2: "tl", iso3: "tls", flag_emoji: "🇹🇱", en_name: "Timor-Leste", ru_name: "Восточный Тимор", aliases: &["тимор"] },
    CountryEntry { iso2: "tm", iso3: "tkm", flag_emoji: "🇹🇲", en_name: "Turkmenistan", ru_name: "Туркменистан", aliases: &["туркмен", "ashgabat", "ашхабад"] },
    CountryEntry { iso2: "tn", iso3: "tun", flag_emoji: "🇹🇳", en_name: "Tunisia", ru_name: "Тунис", aliases: &["тунис"] },
    CountryEntry { iso2: "to", iso3: "ton", flag_emoji: "🇹🇴", en_name: "Tonga", ru_name: "Тонга", aliases: &["тонга"] },
    CountryEntry { iso2: "tr", iso3: "tur", flag_emoji: "🇹🇷", en_name: "Turkey", ru_name: "Турция", aliases: &["turkiye", "турц", "турец", "istanbul", "ankara", "izmir", "antalya", "стамб", "стамбул", "анкара", "измир", "анталья"] },
    CountryEntry { iso2: "tt", iso3: "tto", flag_emoji: "🇹🇹", en_name: "Trinidad and Tobago", ru_name: "Тринидад и Тобаго", aliases: &["тринидад"] },
    CountryEntry { iso2: "tv", iso3: "tuv", flag_emoji: "🇹🇻", en_name: "Tuvalu", ru_name: "Тувалу", aliases: &["тувалу"] },
    CountryEntry { iso2: "tw", iso3: "twn", flag_emoji: "🇹🇼", en_name: "Taiwan", ru_name: "Тайвань", aliases: &["тайван", "taipei", "тайбэй"] },
    CountryEntry { iso2: "tz", iso3: "tza", flag_emoji: "🇹🇿", en_name: "Tanzania", ru_name: "Танзания", aliases: &["танзан"] },
    CountryEntry { iso2: "ua", iso3: "ukr", flag_emoji: "🇺🇦", en_name: "Ukraine", ru_name: "Украина", aliases: &["украин", "kyiv", "kiev", "lviv", "odesa", "kharkiv", "киев", "львов", "одесса", "харьков"] },
    CountryEntry { iso2: "ug", iso3: "uga", flag_emoji: "🇺🇬", en_name: "Uganda", ru_name: "Уганда", aliases: &["уганд", "kampala"] },
    CountryEntry { iso2: "um", iso3: "umi", flag_emoji: "🇺🇲", en_name: "United States Minor Outlying Islands", ru_name: "Внешние малые острова США", aliases: &[] },
    CountryEntry { iso2: "un", iso3: "uno", flag_emoji: "🇺🇳", en_name: "United Nations", ru_name: "ООН", aliases: &["оон"] },
    CountryEntry { iso2: "us", iso3: "usa", flag_emoji: "🇺🇸", en_name: "United States", ru_name: "США", aliases: &["america", "united states of america", "сша", "америк", "штаты", "new york", "nyc", "los angeles", "chicago", "miami", "dallas", "ashburn", "seattle", "san jose", "san francisco", "atlanta", "phoenix", "boston", "houston", "new jersey", "silicon valley", "нью-йорк", "нью йорк", "лос-анджелес", "лос анджелес", "чикаго", "майами", "даллас", "эшберн", "сиэтл", "сан-хосе", "сан-франциско", "атланта", "бостон", "хьюстон"] },
    CountryEntry { iso2: "uy", iso3: "ury", flag_emoji: "🇺🇾", en_name: "Uruguay", ru_name: "Уругвай", aliases: &["уругвай", "montevideo", "монтевидео"] },
    CountryEntry { iso2: "uz", iso3: "uzb", flag_emoji: "🇺🇿", en_name: "Uzbekistan", ru_name: "Узбекистан", aliases: &["узбек", "tashkent", "ташкент"] },
    CountryEntry { iso2: "va", iso3: "vat", flag_emoji: "🇻🇦", en_name: "Vatican City", ru_name: "Ватикан", aliases: &["ватикан", "vatican"] },
    CountryEntry { iso2: "vc", iso3: "vct", flag_emoji: "🇻🇨", en_name: "Saint Vincent and the Grenadines", ru_name: "Сент-Винсент и Гренадины", aliases: &["сент-винсент"] },
    CountryEntry { iso2: "ve", iso3: "ven", flag_emoji: "🇻🇪", en_name: "Venezuela", ru_name: "Венесуэла", aliases: &["венесуэл", "caracas", "каракас"] },
    CountryEntry { iso2: "vg", iso3: "vgb", flag_emoji: "🇻🇬", en_name: "British Virgin Islands", ru_name: "Британские Виргинские острова", aliases: &["виргинские"] },
    CountryEntry { iso2: "vi", iso3: "vir", flag_emoji: "🇻🇮", en_name: "U.S. Virgin Islands", ru_name: "Американские Виргинские острова", aliases: &[] },
    CountryEntry { iso2: "vn", iso3: "vnm", flag_emoji: "🇻🇳", en_name: "Vietnam", ru_name: "Вьетнам", aliases: &["viet nam", "вьетнам", "hanoi", "ho chi minh", "saigon", "ханой", "хошимин", "сайгон"] },
    CountryEntry { iso2: "vu", iso3: "vut", flag_emoji: "🇻🇺", en_name: "Vanuatu", ru_name: "Вануату", aliases: &["вануату"] },
    CountryEntry { iso2: "wf", iso3: "wlf", flag_emoji: "🇼🇫", en_name: "Wallis and Futuna", ru_name: "Уоллис и Футуна", aliases: &["уоллис"] },
    CountryEntry { iso2: "ws", iso3: "wsm", flag_emoji: "🇼🇸", en_name: "Samoa", ru_name: "Самоа", aliases: &["самоа"] },
    CountryEntry { iso2: "xk", iso3: "xkx", flag_emoji: "🇽🇰", en_name: "Kosovo", ru_name: "Косово", aliases: &["косов", "pristina", "приштина"] },
    CountryEntry { iso2: "ye", iso3: "yem", flag_emoji: "🇾🇪", en_name: "Yemen", ru_name: "Йемен", aliases: &["йемен", "sanaa"] },
    CountryEntry { iso2: "yt", iso3: "myt", flag_emoji: "🇾🇹", en_name: "Mayotte", ru_name: "Майотта", aliases: &["майотт"] },
    CountryEntry { iso2: "za", iso3: "zaf", flag_emoji: "🇿🇦", en_name: "South Africa", ru_name: "ЮАР", aliases: &["юар", "южная африка", "johannesburg", "cape town", "йоханнесбург", "кейптаун"] },
    CountryEntry { iso2: "zm", iso3: "zmb", flag_emoji: "🇿🇲", en_name: "Zambia", ru_name: "Замбия", aliases: &["замби", "lusaka"] },
    CountryEntry { iso2: "zw", iso3: "zwe", flag_emoji: "🇿🇼", en_name: "Zimbabwe", ru_name: "Зимбабве", aliases: &["зимбабв", "harare"] },
];

/// Normalizes text for case-insensitive, `ё`->`е`, accent-folded country/search matching.
#[must_use]
pub fn normalize_search_text(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    for raw in input.chars() {
        for ch in raw.to_lowercase() {
            let mapped = match ch {
                'ё' => 'е',
                'á' | 'à' | 'â' | 'ä' | 'ã' | 'å' | 'ā' => 'a',
                'é' | 'è' | 'ê' | 'ë' | 'ē' => 'e',
                'í' | 'ì' | 'î' | 'ï' | 'ī' | 'ı' => 'i',
                'ó' | 'ò' | 'ô' | 'ö' | 'õ' | 'ø' | 'ō' => 'o',
                'ú' | 'ù' | 'û' | 'ü' | 'ū' => 'u',
                'ñ' | 'ń' => 'n',
                'ç' | 'ć' | 'č' => 'c',
                'ş' | 'š' | 'ś' => 's',
                'ğ' => 'g',
                'ł' => 'l',
                'ž' | 'ź' | 'ż' => 'z',
                other => other,
            };
            out.push(mapped);
        }
    }
    out
}

fn iso2_index() -> &'static HashMap<&'static str, &'static CountryEntry> {
    static INDEX: OnceLock<HashMap<&'static str, &'static CountryEntry>> = OnceLock::new();
    INDEX.get_or_init(|| {
        let mut map = HashMap::with_capacity(COUNTRIES.len());
        for entry in COUNTRIES {
            map.insert(entry.iso2, entry);
        }
        map
    })
}

/// Looks up a country by ISO-2 code (case-insensitive, mapping `"uk"` -> `"gb"`).
#[must_use]
pub fn find_country_by_iso2(code: &str) -> Option<&'static CountryEntry> {
    let trimmed = code.trim().to_ascii_lowercase();
    let canonical = if trimmed == "uk" { "gb" } else { trimmed.as_str() };
    iso2_index().get(canonical).copied()
}

/// Decodes the first Unicode Regional Indicator flag emoji pair (`U+1F1E6..=U+1F1FF`) in `text`.
#[must_use]
pub fn country_from_flag_emoji(text: &str) -> Option<&'static CountryEntry> {
    let mut prev: Option<u8> = None;
    for ch in text.chars() {
        let code = ch as u32;
        if (0x1F1E6..=0x1F1FF).contains(&code) {
            let letter = (code - 0x1F1E6) as u8 + b'a';
            if let Some(first) = prev {
                let buf = [first, letter];
                if let Ok(iso2) = std::str::from_utf8(&buf) {
                    if let Some(entry) = find_country_by_iso2(iso2) {
                        return Some(entry);
                    }
                }
                prev = Some(letter);
            } else {
                prev = Some(letter);
            }
        } else {
            prev = None;
        }
    }
    None
}

fn is_word_char(c: char) -> bool {
    c.is_alphanumeric()
}

/// Checks if `needle` appears in `haystack` bounded by non-alphanumeric chars on both sides.
fn contains_whole_phrase(haystack: &str, needle: &str) -> bool {
    if needle.is_empty() {
        return false;
    }
    let mut start = 0usize;
    while let Some(rel) = haystack[start..].find(needle) {
        let idx = start + rel;
        let end = idx + needle.len();
        let left_ok = haystack[..idx].chars().next_back().is_none_or(|c| !is_word_char(c));
        let right_ok = haystack[end..].chars().next().is_none_or(|c| !is_word_char(c));
        if left_ok && right_ok {
            return true;
        }
        if let Some(step) = haystack[idx..].chars().next().map(char::len_utf8) {
            start = idx + step;
        } else {
            break;
        }
    }
    false
}

/// Checks if a Cyrillic/Latin stem (len >= 4) matches the start of any word token in `tokens`.
fn matches_token_prefix(tokens: &[&str], stem: &str) -> bool {
    tokens.iter().any(|tok| tok.starts_with(stem))
}

struct PhraseCandidate {
    phrase: String,
    entry: &'static CountryEntry,
    is_iso3: bool,
    is_stem_safe: bool,
}

fn phrase_candidates() -> &'static [PhraseCandidate] {
    static LIST: OnceLock<Vec<PhraseCandidate>> = OnceLock::new();
    LIST.get_or_init(|| {
        let mut items: Vec<PhraseCandidate> = Vec::new();
        for entry in COUNTRIES {
            let en = normalize_search_text(entry.en_name);
            let ru = normalize_search_text(entry.ru_name);
            if en.chars().count() >= 3 {
                items.push(PhraseCandidate {
                    phrase: en,
                    entry,
                    is_iso3: false,
                    is_stem_safe: false,
                });
            }
            if ru.chars().count() >= 2 {
                // Keep 2-char RU acronym like "рф" exact-word-only; longer RU names match whole word.
                items.push(PhraseCandidate {
                    phrase: ru,
                    entry,
                    is_iso3: false,
                    is_stem_safe: false,
                });
            }
            items.push(PhraseCandidate {
                phrase: entry.iso3.to_string(),
                entry,
                is_iso3: true,
                is_stem_safe: false,
            });
            for &alias in entry.aliases {
                let norm = normalize_search_text(alias);
                let char_len = norm.chars().count();
                if char_len < 2 {
                    continue;
                }
                // Ambiguous ultra-short English aliases ("uk" is fine exact-only; "la" must not match Poland)
                let is_cyril = norm.chars().any(|c| ('\u{0400}'..='\u{04FF}').contains(&c));
                let stem_safe = is_cyril && char_len >= 4 && !norm.contains(' ') && !norm.contains('-');
                items.push(PhraseCandidate {
                    phrase: norm,
                    entry,
                    is_iso3: false,
                    is_stem_safe: stem_safe,
                });
            }
        }
        // Longest phrases first so "United States" / "Saint Petersburg" / "South Korea" win cleanly.
        items.sort_by_key(|a| std::cmp::Reverse(a.phrase.chars().count()));
        items
    })
}

/// Ambiguous 2-letter English words / common non-country tokens that should NOT match as bare
/// country codes unless strictly bracketed/uppercased in a node label.
const AMBIGUOUS_ISO2_LOWER: &[&str] = &[
    "ad", "ai", "am", "as", "at", "be", "by", "cc", "cd", "cf", "cg", "ck", "cm", "co", "cu",
    "cv", "do", "eg", "er", "es", "et", "fm", "ga", "gd", "ge", "gg", "gi", "gl", "gm", "gn",
    "gp", "gq", "gt", "gu", "gw", "gy", "he", "hm", "hn", "hr", "ht", "id", "ie", "im", "in",
    "io", "is", "it", "la", "lb", "lc", "li", "lr", "ls", "ly", "ma", "mc", "me", "mg", "mh",
    "ml", "mm", "mn", "mo", "mp", "mq", "mr", "ms", "mt", "mu", "mv", "mw", "mx", "my", "mz",
    "na", "nc", "ne", "nf", "ng", "ni", "no", "nr", "nu", "om", "or", "pa", "pe", "pf", "pg",
    "ph", "pm", "pn", "pr", "ps", "pw", "py", "re", "sa", "sb", "sc", "sd", "sh", "si", "sj",
    "sl", "sm", "sn", "so", "sr", "ss", "st", "sv", "sx", "sy", "sz", "tc", "td", "tf", "tg",
    "tk", "tl", "tm", "tn", "to", "tt", "tv", "tz", "um", "un", "uy", "va", "vc", "ve", "vg",
    "vi", "vn", "vu", "wf", "ws", "ye", "yt",
];

fn match_iso2_in_raw_name(raw: &str) -> Option<&'static CountryEntry> {
    let bytes = raw.as_bytes();
    let len = bytes.len();
    let mut i = 0usize;
    while i < len {
        // Advance to start of an ASCII alphabetic run (ignoring UTF-8 multibyte chars safely)
        if !bytes[i].is_ascii_alphabetic() {
            i += 1;
            continue;
        }
        let start = i;
        while i < len && bytes[i].is_ascii_alphabetic() {
            i += 1;
        }
        let run_len = i - start;
        if run_len != 2 {
            continue;
        }
        let prev_byte = start.checked_sub(1).and_then(|idx| bytes.get(idx)).copied();
        let next_byte = bytes.get(i).copied();
        let left_is_bracket = matches!(prev_byte, Some(b'[') | Some(b'('));
        let right_is_bracket = matches!(next_byte, Some(b']') | Some(b')'));
        let token = &raw[start..i];
        let is_upper = token.chars().all(|c| c.is_ascii_uppercase());
        let lower = token.to_ascii_lowercase();

        // Require non-alnum boundary (prevents matching "ru1x" or "vk2a"; digits before/after are handled carefully)
        let left_ok = start == 0 || !bytes[start - 1].is_ascii_alphanumeric();
        let right_ok = i == len || !bytes[i].is_ascii_alphabetic();
        if !left_ok || !right_ok {
            continue;
        }

        // Skip common relay/network acronyms that happen to collide with ISO-2 codes
        if matches!(lower.as_str(), "ip" | "id" | "io" | "ns" | "mx" | "ws" | "tv" | "ai" | "co" | "me" | "uk")
            && !(left_is_bracket && right_is_bracket)
        {
            if lower == "uk" && is_upper {
                return find_country_by_iso2("gb");
            }
            continue;
        }

        if let Some(entry) = find_country_by_iso2(&lower) {
            if is_upper || (left_is_bracket && right_is_bracket) || !AMBIGUOUS_ISO2_LOWER.contains(&lower.as_str()) {
                // Ensure a trailing digit like "de1" or standalone "DE" / "ES - #30" is allowed,
                // while rejecting e.g. "in" / "es" / "it" inside normal lowercase words.
                if is_upper || left_is_bracket && right_is_bracket {
                    return Some(entry);
                }
                if next_byte.is_none_or(|b| !b.is_ascii_alphanumeric()) {
                    return Some(entry);
                }
            }
        }
    }
    None
}

fn match_country_in_name(raw_name: &str) -> Option<&'static CountryEntry> {
    if raw_name.trim().is_empty() {
        return None;
    }

    // 1. Flag emoji pair always wins (🇨🇦, 🇨🇭, 🇪🇸, 🇬🇷, 🇮🇹, 🇷🇺, ...).
    if let Some(entry) = country_from_flag_emoji(raw_name) {
        return Some(entry);
    }

    // 2. Normalized multi-word phrases, full EN/RU names, cities, and Cyrillic stems.
    let norm = normalize_search_text(raw_name);
    let tokens: Vec<&str> = norm
        .split(|c: char| !is_word_char(c))
        .filter(|t| !t.is_empty())
        .collect();

    for cand in phrase_candidates() {
        if cand.is_iso3 {
            // Require uppercase ISO-3 or bracketed/delimited token in node names so words like "per"/"can"/"man"
            // never false-match country codes!
            let upper_iso3 = cand.phrase.to_ascii_uppercase();
            if contains_whole_phrase(raw_name, &upper_iso3) {
                return Some(cand.entry);
            }
            continue;
        }
        if cand.phrase == "uk" {
            if contains_whole_phrase(&norm, "uk") {
                return Some(cand.entry);
            }
            continue;
        }
        if cand.phrase.contains(' ') || cand.phrase.contains('-') {
            if contains_whole_phrase(&norm, &cand.phrase) {
                return Some(cand.entry);
            }
        } else if contains_whole_phrase(&norm, &cand.phrase)
            || (cand.is_stem_safe && matches_token_prefix(&tokens, &cand.phrase))
        {
            // Extra guard against tiny generic Russian stems matching unrelated words
            if cand.phrase == "гол" && !tokens.iter().any(|t| *t == "гол" || t.starts_with("голлан")) {
                continue;
            }
            return Some(cand.entry);
        }
    }

    // 3. Careful ISO-2 code check on the raw name (uppercase / bracketed / unambiguous code).
    match_iso2_in_raw_name(raw_name)
}

fn match_country_in_host(host: &str) -> Option<&'static CountryEntry> {
    let trimmed = host.trim().to_ascii_lowercase();
    if trimmed.is_empty() || trimmed.parse::<std::net::IpAddr>().is_ok() {
        return None;
    }

    // Check first subdomain label like `nl1.example.com`, `de-fra.example.com`, `es.cdn.net`.
    let first_label = trimmed.split('.').next().unwrap_or_default();
    let alpha_prefix: String = first_label.chars().take_while(|c| c.is_ascii_alphabetic()).collect();
    if alpha_prefix.len() == 2
        && !matches!(
            alpha_prefix.as_str(),
            "ns" | "mx" | "ip" | "id" | "io" | "ws" | "tv" | "ai" | "co" | "me" | "go" | "do"
                | "my" | "to" | "as" | "at" | "be" | "by" | "in" | "is" | "it" | "la" | "no" | "or"
                | "so" | "up" | "vk" | "cf" | "db" | "lb" | "vp" | "s" | "v"
        )
    {
        let rest = &first_label[alpha_prefix.len()..];
        if rest.is_empty() || rest.starts_with('-') || rest.chars().all(|c| c.is_ascii_digit()) {
            if let Some(entry) = find_country_by_iso2(&alpha_prefix) {
                return Some(entry);
            }
        }
    }
    None
}

/// Lowest-priority provider-to-country defaults for nodes whose name/tag identifies a known
/// domestic cloud provider without specifying an explicit country/city/flag emoji.
fn infer_default_provider_country(name: &str, group: &str) -> Option<&'static str> {
    let name_norm = normalize_search_text(name);
    let group_norm = normalize_search_text(group);
    let is_vk_provider = |s: &str| {
        contains_whole_phrase(s, "vk")
            || contains_whole_phrase(s, "vk cloud")
            || contains_whole_phrase(s, "vkcloud")
    };
    if is_vk_provider(&name_norm) || is_vk_provider(&group_norm) {
        return Some("ru");
    }
    None
}

/// Infers a lowercase ISO-2 country code (e.g. `"es"`, `"gr"`, `"it"`, `"ca"`, `"ch"`, `"ru"`)
/// from profile metadata using word-boundary-safe rules.
#[must_use]
pub fn infer_country_code_from_parts(name: &str, group: &str, host: Option<&str>) -> Option<&'static str> {
    if let Some(entry) = match_country_in_name(name) {
        return Some(entry.iso2);
    }
    if let Some(h) = host {
        if let Some(entry) = match_country_in_host(h) {
            return Some(entry.iso2);
        }
    }
    if !group.trim().is_empty() {
        let lower_group = group.trim().to_ascii_lowercase();
        // Skip backend default group names like "sing-box" / "xray"
        if !matches!(lower_group.as_str(), "sing-box" | "xray" | "vless" | "vmess" | "trojan" | "shadowsocks") {
            if let Some(entry) = match_country_in_name(group) {
                return Some(entry.iso2);
            }
        }
    }
    infer_default_provider_country(name, group)
}

/// Resolves the canonical lowercase ISO-2 country code for a [`ServerProfile`].
/// Uses stored `profile.country_code` when valid, otherwise infers it from `name`/`host`/`group`.
#[must_use]
pub fn infer_country_code(profile: &ServerProfile) -> Option<String> {
    if let Some(ref existing) = profile.country_code {
        if let Some(entry) = find_country_by_iso2(existing) {
            return Some(entry.iso2.to_string());
        }
    }
    infer_country_code_from_parts(&profile.name, &profile.group, profile.host.as_deref())
        .map(str::to_string)
}

/// Backfills `profile.country_code` if empty or invalid. Returns `true` if the field was updated.
pub fn backfill_profile_country_code(profile: &mut ServerProfile) -> bool {
    if let Some(ref existing) = profile.country_code {
        if let Some(entry) = find_country_by_iso2(existing) {
            if existing != entry.iso2 {
                profile.country_code = Some(entry.iso2.to_string());
                return true;
            }
            return false;
        }
    }
    if let Some(inferred) =
        infer_country_code_from_parts(&profile.name, &profile.group, profile.host.as_deref())
    {
        profile.country_code = Some(inferred.to_string());
        return true;
    }
    false
}

/// Returns all countries whose ISO codes, EN/RU names, or aliases match a normalized query token.
#[must_use]
pub fn matching_countries_for_token(token: &str) -> Vec<&'static CountryEntry> {
    let norm = normalize_search_text(token.trim());
    if norm.is_empty() {
        return Vec::new();
    }

    // Direct flag emoji query (e.g., searching "🇪🇸")
    if let Some(entry) = country_from_flag_emoji(&norm) {
        return vec![entry];
    }

    let char_len = norm.chars().count();
    let is_cyrillic = norm.chars().any(|c| ('\u{0400}'..='\u{04FF}').contains(&c));
    let mut hits: Vec<&'static CountryEntry> = Vec::new();

    for entry in COUNTRIES {
        let matched = if char_len == 2 {
            let mapped = if norm == "uk" { "gb" } else { norm.as_str() };
            entry.iso2 == mapped
                || normalize_search_text(entry.ru_name) == norm
                || entry.aliases.iter().any(|&a| normalize_search_text(a) == norm)
        } else {
            let en = normalize_search_text(entry.en_name);
            let ru = normalize_search_text(entry.ru_name);
            entry.iso3 == norm
                || en == norm
                || ru == norm
                || (char_len >= 3 && (en.starts_with(&norm) || ru.starts_with(&norm)))
                || entry.aliases.iter().any(|&a| {
                    let an = normalize_search_text(a);
                    if an == norm {
                        return true;
                    }
                    if char_len >= 3 && an.starts_with(&norm) {
                        return true;
                    }
                    // Allow Russian user queries like "испания" / "греции" / "канадский" to hit stem "испан" / "грец" / "канад"
                    if is_cyrillic && an.chars().count() >= 4 && norm.starts_with(&an) {
                        return true;
                    }
                    // Allow English exact/prefix matching on multi-word city/country aliases
                    if !is_cyrillic && char_len >= 4 && an.chars().count() >= 4 && norm.starts_with(&an) {
                        return true;
                    }
                    false
                })
        };

        if matched {
            hits.push(entry);
        }
    }

    hits
}

/// Checks if a normalized query token matches any relay brand trigger and whether the profile haystack matches it.
#[must_use]
pub fn brand_match_score(token: &str, name_and_host_norm: &str) -> u32 {
    let norm = normalize_search_text(token.trim());
    if norm.is_empty() {
        return 0;
    }
    let tokens: Vec<&str> = name_and_host_norm
        .split(|c: char| !is_word_char(c))
        .filter(|t| !t.is_empty())
        .collect();

    for brand in RELAY_BRANDS {
        let query_hits_brand = brand.triggers.iter().any(|&t| {
            let tn = normalize_search_text(t);
            norm == tn || (norm.chars().count() >= 3 && (tn.starts_with(&norm) || norm.starts_with(&tn)))
        });
        if !query_hits_brand {
            continue;
        }
        let profile_hits_brand = brand.match_terms.iter().any(|&term| {
            let tn = normalize_search_text(term);
            if tn.chars().count() <= 3 {
                tokens.iter().any(|tok| *tok == tn)
            } else {
                contains_whole_phrase(name_and_host_norm, &tn)
            }
        });
        if profile_hits_brand {
            return 105;
        }
    }
    0
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::HashSet;

    #[test]
    fn test_catalog_matches_all_252_flags() {
        let mut seen = HashSet::new();
        for entry in COUNTRIES {
            assert_eq!(entry.iso2.len(), 2, "iso2 must be 2 chars: {}", entry.iso2);
            assert!(
                entry.iso2.chars().all(|c| c.is_ascii_lowercase()),
                "iso2 must be lowercase: {}",
                entry.iso2
            );
            assert!(seen.insert(entry.iso2), "duplicate iso2: {}", entry.iso2);
            assert_eq!(entry.iso3.len(), 3, "iso3 must be 3 chars: {}", entry.iso3);
            assert!(
                country_from_flag_emoji(entry.flag_emoji).is_some_and(|e| e.iso2 == entry.iso2),
                "flag emoji mismatch for {}: {}",
                entry.iso2,
                entry.flag_emoji
            );
        }

        // Cross-check against assets/flags/ directory on disk when run from workspace
        let flags_dir = std::path::Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("..")
            .join("..")
            .join("assets")
            .join("flags");
        if flags_dir.is_dir() {
            let mut missing = Vec::new();
            for entry in COUNTRIES {
                if !flags_dir.join(format!("{}.png", entry.iso2)).is_file() {
                    missing.push(entry.iso2);
                }
            }
            assert!(missing.is_empty(), "missing flag PNGs: {:?}", missing);
        }
        assert!(COUNTRIES.len() >= 250, "expected full ISO-3166 coverage, got {}", COUNTRIES.len());
    }

    #[test]
    fn test_infer_country_code_vpn_locations_and_cities() {
        let cases = [
            ("Canada — #18", Some("ca")),
            ("Switzerland — #22", Some("ch")),
            ("Spain — #30", Some("es")),
            ("Greece — #38", Some("gr")),
            ("Italy — #40", Some("it")),
            ("The Netherlands — #44", Some("nl")),
            ("Poland — #53", Some("pl")),
            ("France — #33", Some("fr")),
            ("Germany — #28", Some("de")),
            ("United States — #59", Some("us")),
            ("Russia — Moscow #1", Some("ru")),
            ("СПб Быстрый", Some("ru")),
            ("🇨🇦 Toronto", Some("ca")),
            ("🇨🇭 Zurich", Some("ch")),
            ("🇪🇸 Madrid", Some("es")),
            ("🇬🇷 Athens", Some("gr")),
            ("🇮🇹 Milan", Some("it")),
            ("🇷🇺 РФ Relay", Some("ru")),
            ("🇬🇧 London #2", Some("gb")),
            ("UK — Manchester", Some("gb")),
            ("[TR] Istanbul", Some("tr")),
            ("JP Tokyo Direct", Some("jp")),
            ("SG Singapore", Some("sg")),
            ("España Barcelona", Some("es")),
            ("Türkiye #1", Some("tr")),
            ("Czech Republic #4", Some("cz")),
            ("South Korea Seoul", Some("kr")),
            ("Kazakhstan Almaty", Some("kz")),
        ];
        for (name, expected) in cases {
            assert_eq!(
                infer_country_code_from_parts(name, "xray", None),
                expected,
                "failed for name '{}'",
                name
            );
        }
    }

    #[test]
    fn test_zero_false_positives_for_short_codes_and_brands() {
        // VK Cloud nodes default to Russia when no explicit country/city/flag emoji is present
        assert_eq!(infer_country_code_from_parts("VK — #4", "xray", None), Some("ru"));
        assert_eq!(infer_country_code_from_parts("VK Cloud — #2", "xray", None), Some("ru"));
        assert_eq!(infer_country_code_from_parts("vkcloud node", "xray", None), Some("ru"));
        assert_eq!(infer_country_code_from_parts("VK — #1", "xray", Some("vk1.example.com")), Some("ru"));
        // Explicit country ALWAYS takes precedence over default VK Cloud -> RU mapping
        assert_eq!(infer_country_code_from_parts("VK — Germany", "xray", None), Some("de"));
        assert_eq!(infer_country_code_from_parts("VK Netherlands", "xray", None), Some("nl"));
        assert_eq!(infer_country_code_from_parts("🇩🇪 VK Relay", "xray", None), Some("de"));
        // Substrings containing "vk" inside another word must NOT default to RU
        assert_eq!(infer_country_code_from_parts("Vkontakte Relay", "xray", None), None);
        assert_eq!(infer_country_code_from_parts("DevKey Server", "xray", None), None);
        assert_eq!(infer_country_code_from_parts("United States — #59", "xray", None), Some("us"));
        assert_eq!(infer_country_code_from_parts("Poland — #53", "xray", None), Some("pl"));
        assert_eq!(infer_country_code_from_parts("Fast Node in Cloud", "xray", None), None);
        assert_eq!(infer_country_code_from_parts("Best Private Server", "xray", None), None);
        assert_eq!(infer_country_code_from_parts("Per-User Relay", "xray", None), None);
    }
}
