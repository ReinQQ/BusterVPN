#include "pch.h"
#include "AppIconHelper.h"
#include "FfiBridge.h"
#include "ThemeManager.h"

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace BusterVPN {

namespace {

std::string ToLowerAscii(std::string s) {
    for (auto& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string ExtractBasename(const std::string& pathOrName) {
    const auto slash = pathOrName.find_last_of("\\/");
    return (slash == std::string::npos) ? pathOrName : pathOrName.substr(slash + 1);
}

std::wstring FriendlyFromExe(const std::string& exeName) {
    std::string base = ExtractBasename(exeName);
    const std::string lower = ToLowerAscii(base);
    if (lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".exe") == 0) {
        base = base.substr(0, base.size() - 4);
    }
    if (!base.empty()) {
        base[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(base[0])));
    }
    return Utf8ToWide(base);
}

const std::unordered_map<std::string, AppIconDescriptor>& ExeRegistry() {
    static const std::unordered_map<std::string, AppIconDescriptor> kMap = {
        // Browsers
        { "firefox.exe",              { "firefox",      L"Firefox",         false, false } },
        { "chrome.exe",               { "chrome",       L"Chrome",          false, false } },
        { "thorium.exe",              { "chrome",       L"Thorium",         false, false } },
        { "msedge.exe",               { "edge",         L"Edge",            false, false } },
        { "msedgewebview2.exe",       { "edge",         L"WebView2",        false, false } },
        { "brave.exe",                { "brave",        L"Brave",           false, false } },
        { "opera.exe",                { "opera",        L"Opera",           false, false } },
        { "opera_gx.exe",             { "opera-gx",     L"Opera GX",        false, false } },
        { "operagx.exe",              { "opera-gx",     L"Opera GX",        false, false } },
        { "vivaldi.exe",              { "vivaldi",      L"Vivaldi",         false, false } },
        { "browser.exe",              { "yandex",       L"Yandex Browser",  false, false } },
        { "yandex.exe",               { "yandex",       L"Yandex",          false, false } },
        { "arc.exe",                  { "arc",          L"Arc",             false, false } },

        // Messengers & Social
        { "telegram.exe",             { "telegram",     L"Telegram",        false, false } },
        { "tgwsproxy_windows.exe",    { "telegram",     L"Telegram Proxy",  false, false } },
        { "ayugram.exe",              { "telegram",     L"AyuGram",         false, false } },
        { "discord.exe",              { "discord",      L"Discord",         false, false } },
        { "discordptb.exe",           { "discord",      L"Discord PTB",     false, false } },
        { "discordcanary.exe",        { "discord",      L"Discord Canary",  false, false } },
        { "whatsapp.exe",             { "whatsapp",     L"WhatsApp",        false, false } },
        { "viber.exe",                { "viber",        L"Viber",           false, false } },
        { "slack.exe",                { "slack",        L"Slack",           false, false } },
        { "zoom.exe",                 { "zoom",         L"Zoom",            false, false } },
        { "teams.exe",                { "teams",        L"Teams",           false, false } },
        { "ms-teams.exe",             { "teams",        L"Teams",           false, false } },
        { "skype.exe",                { "skype",        L"Skype",           false, false } },

        // Gaming & Media
        { "steam.exe",                { "steam",        L"Steam",           false, false } },
        { "steamwebhelper.exe",       { "steam",        L"Steam",           false, false } },
        { "epicgameslauncher.exe",    { "epic-games",   L"Epic Games",      true,  false } },
        { "epicwebhelper.exe",        { "epic-games",   L"Epic Games",      true,  false } },
        { "battle.net.exe",           { "battlenet",    L"Battle.net",      false, false } },
        { "riotclientservices.exe",   { "riot",         L"Riot Client",     false, false } },
        { "riotclientux.exe",         { "riot",         L"Riot Client",     false, false } },
        { "valorant.exe",             { "valorant",     L"VALORANT",        false, false } },
        { "valorant-win64-shipping.exe", { "valorant",  L"VALORANT",        false, false } },
        { "leagueclient.exe",         { "league",       L"League",          false, false } },
        { "leagueclientux.exe",       { "league",       L"League",          false, false } },
        { "eadesktop.exe",            { "ea",           L"EA App",          false, false } },
        { "eabackgroundservice.exe",  { "ea",           L"EA App",          false, false } },
        { "upc.exe",                  { "ubisoft",      L"Ubisoft",         false, false } },
        { "ubisoftconnect.exe",       { "ubisoft",      L"Ubisoft",         false, false } },
        { "galaxyclient.exe",         { "gog",          L"GOG Galaxy",      false, false } },
        { "javaw.exe",                { "java",         L"Java",            false, false } },
        { "java.exe",                 { "java",         L"Java",            false, false } },
        { "prismlauncher.exe",        { "minecraft",    L"Minecraft",       false, false } },
        { "minecraft.exe",            { "minecraft",    L"Minecraft",       false, false } },
        { "robloxplayerbeta.exe",     { "roblox",       L"Roblox",          false, false } },
        { "spotify.exe",              { "spotify",      L"Spotify",         false, false } },
        { "obs64.exe",                { "obs",          L"OBS Studio",      false, false } },
        { "obs32.exe",                { "obs",          L"OBS Studio",      false, false } },

        // Dev, System & Network Tools
        { "code.exe",                 { "vscode",       L"VS Code",         false, false } },
        { "git.exe",                  { "git",          L"Git",             false, false } },
        { "docker.exe",               { "docker",       L"Docker",          false, false } },
        { "docker desktop.exe",       { "docker",       L"Docker",          false, false } },
        { "windowsterminal.exe",      { "terminal",     L"Terminal",        false, false } },
        { "pwsh.exe",                 { "powershell",   L"PowerShell",      false, false } },
        { "powershell.exe",           { "powershell",   L"PowerShell",      false, false } },
        { "qbittorrent.exe",          { "qbittorrent",  L"qBittorrent",     false, false } },
        { "postman.exe",              { "postman",      L"Postman",         false, false } },
        { "python.exe",               { "python",       L"Python",          false, false } },
        { "pythonw.exe",              { "python",       L"Python",          false, false } },
        { "node.exe",                 { "nodejs",       L"Node.js",         false, false } },
        { "cursor.exe",               { "cursor",       L"Cursor",          true,  false } },
        { "notion.exe",               { "notion",       L"Notion",          false, false } },
        { "figma.exe",                { "figma",        L"Figma",           false, false } },
        { "linear.exe",               { "linear",       L"Linear",          false, false } },
        { "claude.exe",               { "claude",       L"Claude",          false, false } },
        { "protonvpn.exe",            { "proton",       L"Proton VPN",      false, false } },
        { "protonvpn.client.exe",     { "proton",       L"Proton VPN",      false, false } },
        { "vk.exe",                   { "vk",           L"VK",              false, false } },
        { "vkplay.exe",               { "vk",           L"VK Play",         false, false } },
        { "vkcalls.exe",              { "vk",           L"VK Calls",        false, false } },
        { "warp-svc.exe",             { "cloudflare",   L"Cloudflare WARP", false, false } },
        { "cloudflare warp.exe",      { "cloudflare",   L"Cloudflare WARP", false, false } },
        { "adguard.exe",              { "adguard",      L"AdGuard",         false, false } },
        { "ag_dns.exe",               { "adguard",      L"AdGuard DNS",     false, false } },
        { "tailscaled.exe",           { "generic-exe",  L"Tailscale",       false, false } },
        { "explorer.exe",             { "windows",      L"Explorer",        false, false } },

        // BusterVPN binaries
        { "bustervpn.exe",            { "buster-png",   L"BusterVPN",       false, true  } },
        { "buster-app.exe",           { "buster-png",   L"BusterVPN",       false, true  } },
        { "buster-service.exe",       { "buster-png",   L"BusterService",   false, true  } },
        { "sing-box.exe",             { "buster-png",   L"sing-box",        false, true  } },
        { "xray.exe",                 { "buster-png",   L"Xray",            false, true  } },
    };
    return kMap;
}

struct KeywordIconEntry {
    const char* keyword;
    AppIconDescriptor desc;
    bool wholeWord{ false };
};

const std::vector<KeywordIconEntry>& PathFolderHints() {
    static const std::vector<KeywordIconEntry> kHints = {
        { "\\discord\\",       { "discord",    L"Discord",    false, false } },
        { "\\telegram",        { "telegram",   L"Telegram",   false, false } },
        { "\\steam\\",         { "steam",      L"Steam",      false, false } },
        { "\\epic games\\",    { "epic-games", L"Epic Games", true,  false } },
        { "\\riot games\\",    { "riot",       L"Riot",       false, false } },
        { "\\spotify\\",       { "spotify",    L"Spotify",    false, false } },
        { "\\mozilla firefox\\",{ "firefox",   L"Firefox",    false, false } },
        { "\\google\\chrome\\", { "chrome",    L"Chrome",     false, false } },
        { "\\microsoft\\edge\\",{ "edge",      L"Edge",       false, false } },
        { "\\brave",           { "brave",      L"Brave",      false, false } },
        { "\\opera gx",        { "opera-gx",   L"Opera GX",   false, false } },
        { "\\opera\\",         { "opera",      L"Opera",      false, false } },
        { "\\yandex",          { "yandex",     L"Yandex",     false, false } },
        { "\\microsoft vs code\\", { "vscode", L"VS Code",    false, false } },
        { "\\obs-studio\\",    { "obs",        L"OBS Studio", false, false } },
        { "\\ubisoft",         { "ubisoft",    L"Ubisoft",    false, false } },
        { "\\battle.net\\",    { "battlenet",  L"Battle.net", false, false } },
        { "\\roblox\\",        { "roblox",     L"Roblox",     false, false } },
        { "\\adguard",         { "adguard",    L"AdGuard",    false, false } },
        { "\\cloudflare\\",    { "cloudflare", L"Cloudflare", false, false } },
        { "\\cursor\\",        { "cursor",     L"Cursor",     true,  false } },
        { "\\notion\\",        { "notion",     L"Notion",     false, false } },
        { "\\figma\\",         { "figma",      L"Figma",      false, false } },
        { "\\claude\\",        { "claude",     L"Claude",     false, false } },
        { "\\proton",          { "proton",     L"Proton",     false, false } },
        { "\\vk\\",            { "vk",         L"VK",         false, false } },
        { "\\bustervpn\\",     { "buster-png", L"BusterVPN",  false, true  } },
    };
    return kHints;
}

const std::vector<KeywordIconEntry>& ServiceKeywordRegistry() {
    static const std::vector<KeywordIconEntry> kServices = {
        // Branded RU/CIS relays & social services
        { "vk.com",        { "vk",            L"VK",            false, false }, false },
        { "vk.me",         { "vk",            L"VK",            false, false }, false },
        { "vkvideo",       { "vk",            L"VK Video",      false, false }, false },
        { "vkuser",        { "vk",            L"VK",            false, false }, false },
        { "vkontakte",     { "vk",            L"VK",            false, false }, false },
        { "вконтакте",     { "vk",            L"VK",            false, false }, false },
        { "vk",            { "vk",            L"VK",            false, false }, true  },
        { "вк",            { "vk",            L"VK",            false, false }, true  },
        { "rutube",        { "rutube",        L"RuTube",        false, false }, false },
        { "ozon",          { "ozon",          L"Ozon",          false, false }, false },
        { "wildberries",   { "wildberries",   L"Wildberries",   false, false }, false },
        { "kinopoisk",     { "kinopoisk",     L"Кинопоиск",     false, false }, false },
        { "mail.ru",       { "mailru",        L"Mail.ru",       false, false }, false },
        { "mailru",        { "mailru",        L"Mail.ru",       false, false }, false },
        { "odnoklassniki", { "odnoklassniki", L"Одноклассники", false, false }, false },
        { "ok.ru",         { "odnoklassniki", L"Одноклассники", false, false }, false },
        { "sberbank",      { "sber",          L"Сбер",          false, false }, false },
        { "sber",          { "sber",          L"Сбер",          false, false }, true  },
        { "yandex",        { "yandex",        L"Yandex",        false, false }, false },
        { "яндекс",        { "yandex",        L"Yandex",        false, false }, false },
        { "ya.ru",         { "yandex",        L"Yandex",        false, false }, false },

        // Cloud / VPS / Hosting providers
        { "hetzner",       { "hetzner",       L"Hetzner",       false, false }, false },
        { "digitalocean",  { "digitalocean",  L"DigitalOcean",  false, false }, false },
        { "ovhcloud",      { "ovh",           L"OVHcloud",      true,  false }, false },
        { "ovh",           { "ovh",           L"OVH",           true,  false }, true  },
        { "oracle",        { "oracle",        L"Oracle Cloud",  false, false }, false },
        { "amazonaws",     { "aws",           L"AWS",           true,  false }, false },
        { "cloudfront",    { "aws",           L"AWS",           true,  false }, false },
        { "aws",           { "aws",           L"AWS",           true,  false }, true  },
        { "googlecloud",   { "googlecloud",   L"Google Cloud",  false, false }, false },
        { "google cloud",  { "googlecloud",   L"Google Cloud",  false, false }, false },
        { "gcp",           { "googlecloud",   L"Google Cloud",  false, false }, true  },
        { "azure",         { "azure",         L"Azure",         false, false }, false },
        { "akamai",        { "akamai",        L"Akamai",        false, false }, false },
        { "linode",        { "akamai",        L"Linode",        false, false }, false },
        { "vultr",         { "vultr",         L"Vultr",         false, false }, false },
        { "scaleway",      { "scaleway",      L"Scaleway",      false, false }, false },
        { "fastly",        { "fastly",        L"Fastly",        false, false }, false },
        { "cloudflare",    { "cloudflare",    L"Cloudflare",    false, false }, false },
        { "warp",          { "cloudflare",    L"Cloudflare",    false, false }, true  },

        // AI / Dev / Productivity
        { "anthropic",     { "anthropic",     L"Anthropic",     true,  false }, false },
        { "claude",        { "claude",        L"Claude",        false, false }, false },
        { "chatgpt",       { "openai",        L"ChatGPT",       true,  false }, false },
        { "openai",        { "openai",        L"OpenAI",        true,  false }, false },
        { "gemini",        { "gemini",        L"Gemini",        false, false }, false },
        { "perplexity",    { "perplexity",    L"Perplexity",    false, false }, false },
        { "deepseek",      { "deepseek",      L"DeepSeek",      false, false }, false },
        { "cursor",        { "cursor",        L"Cursor",        true,  false }, false },
        { "notion",        { "notion",        L"Notion",        false, false }, false },
        { "figma",         { "figma",         L"Figma",         false, false }, false },
        { "linear",        { "linear",        L"Linear",        false, false }, true  },
        { "github",        { "github",        L"GitHub",        true,  false }, false },
        { "proton",        { "proton",        L"Proton",        false, false }, false },

        // Media, Social & Gaming
        { "youtube",       { "youtube",       L"YouTube",       false, false }, false },
        { "youtu.be",      { "youtube",       L"YouTube",       false, false }, false },
        { "googlevideo",   { "youtube",       L"YouTube",       false, false }, false },
        { "twitch",        { "twitch",        L"Twitch",        false, false }, false },
        { "discord",       { "discord",       L"Discord",       false, false }, false },
        { "telegram",      { "telegram",      L"Telegram",      false, false }, false },
        { "t.me",          { "telegram",      L"Telegram",      false, false }, false },
        { "netflix",       { "netflix",       L"Netflix",       false, false }, false },
        { "nflxvideo",     { "netflix",       L"Netflix",       false, false }, false },
        { "instagram",     { "instagram",     L"Instagram",     false, false }, false },
        { "cdninstagram",  { "instagram",     L"Instagram",     false, false }, false },
        { "twitter",       { "twitter",       L"X / Twitter",   true,  false }, false },
        { "twimg",         { "twitter",       L"X / Twitter",   true,  false }, false },
        { "x.com",         { "twitter",       L"X / Twitter",   true,  false }, true  },
        { "tiktok",        { "tiktok",        L"TikTok",        true,  false }, false },
        { "spotify",       { "spotify",       L"Spotify",       false, false }, false },
        { "soundcloud",    { "soundcloud",    L"SoundCloud",    false, false }, false },
        { "reddit",        { "reddit",        L"Reddit",        false, false }, false },
        { "pinterest",     { "pinterest",     L"Pinterest",     false, false }, false },
        { "apple",         { "apple",         L"Apple",         true,  false }, false },
        { "icloud",        { "apple",         L"iCloud",        true,  false }, false },
        { "microsoft",     { "microsoft",     L"Microsoft",     false, false }, false },
        { "steam",         { "steam",         L"Steam",         false, false }, false },
        { "epicgames",     { "epic-games",    L"Epic Games",    true,  false }, false },
        { "roblox",        { "roblox",        L"Roblox",        false, false }, false },
        { "minecraft",     { "minecraft",     L"Minecraft",     false, false }, false },
        { "battlenet",     { "battlenet",     L"Battle.net",    false, false }, false },
        { "ubisoft",       { "ubisoft",       L"Ubisoft",       false, false }, false },
        { "valorant",      { "valorant",      L"VALORANT",      false, false }, false },
        { "riotgames",     { "riot",          L"Riot",          false, false }, false },
        { "whatsapp",      { "whatsapp",      L"WhatsApp",      false, false }, false },
        { "adguard",       { "adguard",       L"AdGuard",       false, false }, false },
        { "google",        { "google",        L"Google",        false, false }, false },
    };
    return kServices;
}

std::unordered_map<std::wstring, winrt::Microsoft::UI::Xaml::Media::ImageSource>& IconSourceCache() {
    static std::unordered_map<std::wstring, winrt::Microsoft::UI::Xaml::Media::ImageSource> cache;
    return cache;
}

winrt::Microsoft::UI::Xaml::Media::SolidColorBrush& CachedBadgeBrush(bool isLightTheme) {
    static winrt::Microsoft::UI::Xaml::Media::SolidColorBrush s_light{ nullptr };
    static winrt::Microsoft::UI::Xaml::Media::SolidColorBrush s_dark{ nullptr };
    return isLightTheme ? s_light : s_dark;
}

winrt::Microsoft::UI::Xaml::Media::ImageSource ResolveCachedImageSource(
    const AppIconDescriptor& desc,
    bool isLightTheme,
    int rasterPx
) {
    using namespace winrt::Microsoft::UI::Xaml::Media;
    using namespace winrt::Microsoft::UI::Xaml::Media::Imaging;

    std::wstring relPath;
    if (desc.isBusterPng) {
        relPath = L"icons\\icon.png";
    } else {
        std::string stem = desc.iconStem.empty() ? "generic-exe" : desc.iconStem;
        if (desc.hasDarkVariant && !isLightTheme) {
            stem += "-dark";
        }
        relPath = L"icons\\apps\\" + Utf8ToWide(stem) + L".svg";
    }

    const std::wstring cacheKey = relPath + L"#" + std::to_wstring(rasterPx);
    auto& cache = IconSourceCache();
    if (const auto it = cache.find(cacheKey); it != cache.end()) {
        return it->second;
    }

    std::wstring fullPath = ThemeManager::ResolveLocalAssetPath(relPath);
    if (fullPath.empty() && !desc.isBusterPng) {
        fullPath = ThemeManager::ResolveLocalAssetPath(L"icons\\apps\\generic-exe.svg");
    }
    if (fullPath.empty()) {
        return nullptr;
    }

    ImageSource source{ nullptr };
    if (desc.isBusterPng) {
        BitmapImage bmp;
        bmp.DecodePixelWidth(rasterPx);
        bmp.UriSource(winrt::Windows::Foundation::Uri(winrt::hstring(fullPath)));
        source = bmp;
    } else {
        SvgImageSource svg;
        svg.RasterizePixelWidth(static_cast<double>(rasterPx));
        svg.RasterizePixelHeight(static_cast<double>(rasterPx));
        svg.UriSource(winrt::Windows::Foundation::Uri(winrt::hstring(fullPath)));
        source = svg;
    }

    cache.emplace(cacheKey, source);
    return source;
}

} // namespace

AppIconDescriptor AppIconHelper::ResolveProcessIcon(
    const std::string& exeName,
    const std::string& fullPath
) {
    const std::string baseLower = ToLowerAscii(ExtractBasename(exeName.empty() ? fullPath : exeName));
    const auto& reg = ExeRegistry();
    if (const auto it = reg.find(baseLower); it != reg.end()) {
        return it->second;
    }

    if (!fullPath.empty()) {
        const std::string pathLower = ToLowerAscii(fullPath);
        for (const auto& hint : PathFolderHints()) {
            if (pathLower.find(hint.keyword) != std::string::npos) {
                return hint.desc;
            }
        }
    }

    return AppIconDescriptor{
        "generic-exe",
        FriendlyFromExe(exeName.empty() ? fullPath : exeName),
        false,
        false
    };
}

bool IsUtf8WordByte(const std::string& s, size_t idx) {
    if (idx >= s.size()) {
        return false;
    }
    const unsigned char c = static_cast<unsigned char>(s[idx]);
    if (std::isalnum(c) != 0) {
        return true;
    }
    // Treat 2-byte UTF-8 Cyrillic letters (lead 0xD0/0xD1 + cont 0x80..0xBF) as word chars
    // so "вк" matches standalone "вк" without matching inside unrelated Cyrillic words.
    if (c == 0xD0 || c == 0xD1) {
        return true;
    }
    if (c >= 0x80 && c <= 0xBF && idx > 0) {
        const unsigned char prev = static_cast<unsigned char>(s[idx - 1]);
        if (prev == 0xD0 || prev == 0xD1) {
            return true;
        }
    }
    return false;
}

bool ContainsWholeToken(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) {
        return false;
    }
    size_t start = 0;
    while (start < haystack.size()) {
        const size_t pos = haystack.find(needle, start);
        if (pos == std::string::npos) {
            return false;
        }
        const size_t end = pos + needle.size();
        const bool leftOk = (pos == 0) || !IsUtf8WordByte(haystack, pos - 1);
        const bool rightOk = (end >= haystack.size()) || !IsUtf8WordByte(haystack, end);
        if (leftOk && rightOk) {
            return true;
        }
        start = pos + 1;
    }
    return false;
}

std::optional<AppIconDescriptor> AppIconHelper::ResolveServiceIcon(const std::string& text) {
    if (text.empty()) {
        return std::nullopt;
    }
    const std::string lower = ToLowerAscii(text);
    for (const auto& entry : ServiceKeywordRegistry()) {
        const std::string kw = entry.keyword;
        const bool hit = entry.wholeWord
            ? ContainsWholeToken(lower, kw)
            : (lower.find(kw) != std::string::npos);
        if (hit) {
            return entry.desc;
        }
    }
    return std::nullopt;
}

std::optional<LogBadgeMatch> AppIconHelper::ExtractLogBadge(const std::string& logLine) {
    if (logLine.empty()) {
        return std::nullopt;
    }

    const std::string lower = ToLowerAscii(logLine);
    static constexpr const char* kProcMarker = "found process path:";
    if (const auto pos = lower.find(kProcMarker); pos != std::string::npos) {
        std::string rawPath = logLine.substr(pos + std::char_traits<char>::length(kProcMarker));
        while (!rawPath.empty() && (rawPath.front() == ' ' || rawPath.front() == '\t' || rawPath.front() == '"')) {
            rawPath.erase(rawPath.begin());
        }
        while (!rawPath.empty() && (rawPath.back() == ' ' || rawPath.back() == '\t' || rawPath.back() == '"' || rawPath.back() == '\r')) {
            rawPath.pop_back();
        }
        if (!rawPath.empty()) {
            const auto desc = ResolveProcessIcon(ExtractBasename(rawPath), rawPath);
            return LogBadgeMatch{ desc, desc.displayName };
        }
    }

    static constexpr const char* kProcNameMarker = "process_name=";
    if (const auto pos = lower.find(kProcNameMarker); pos != std::string::npos) {
        size_t start = pos + std::char_traits<char>::length(kProcNameMarker);
        size_t end = logLine.find_first_of(" \t,;)]}", start);
        std::string exe = (end == std::string::npos) ? logLine.substr(start) : logLine.substr(start, end - start);
        if (!exe.empty()) {
            const auto desc = ResolveProcessIcon(exe);
            return LogBadgeMatch{ desc, desc.displayName };
        }
    }

    if (const auto svc = ResolveServiceIcon(logLine); svc.has_value()) {
        return LogBadgeMatch{ *svc, svc->displayName };
    }

    return std::nullopt;
}

winrt::Microsoft::UI::Xaml::UIElement AppIconHelper::CreateIconElement(
    const AppIconDescriptor& desc,
    bool isLightTheme,
    double iconSize,
    bool withMicroBadge
) {
    using namespace winrt::Microsoft::UI::Xaml;
    using namespace winrt::Microsoft::UI::Xaml::Controls;
    using namespace winrt::Microsoft::UI::Xaml::Media;

    const int rasterPx = std::clamp(static_cast<int>(std::lround(iconSize * 2.0)), 24, 32);
    Image img;
    img.Width(iconSize);
    img.Height(iconSize);
    img.Stretch(Stretch::Uniform);
    img.HorizontalAlignment(HorizontalAlignment::Center);
    img.VerticalAlignment(VerticalAlignment::Center);
    if (auto src = ResolveCachedImageSource(desc, isLightTheme, rasterPx)) {
        img.Source(src);
    }

    if (!withMicroBadge) {
        return img;
    }

    auto& badgeBrush = CachedBadgeBrush(isLightTheme);
    if (!badgeBrush) {
        badgeBrush = SolidColorBrush(
            isLightTheme
                ? winrt::Windows::UI::Color{ 0x10, 0x0F, 0x17, 0x2A }
                : winrt::Windows::UI::Color{ 0x18, 0xFF, 0xFF, 0xFF }
        );
    }

    Border badge;
    const double pad = 4.0;
    badge.Width(iconSize + pad * 2.0);
    badge.Height(iconSize + pad * 2.0);
    badge.CornerRadius(CornerRadiusHelper::FromUniformRadius(6.0));
    badge.VerticalAlignment(VerticalAlignment::Center);
    badge.Background(badgeBrush);
    badge.Child(img);
    return badge;
}

void AppIconHelper::ClearCache() {
    IconSourceCache().clear();
    CachedBadgeBrush(true) = nullptr;
    CachedBadgeBrush(false) = nullptr;
}

} // namespace BusterVPN
