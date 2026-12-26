#if defined(BUSTER_USE_PCH)
#include "pch.h"
#endif

#include "Localization.h"
#include "FfiBridge.h"

#include <cctype>
#include <sstream>

namespace BusterVPN {

namespace {

bool EqualsAsciiCI(const std::string& a, const char* b) {
    size_t i = 0;
    while (i < a.size() && b[i] != '\0') {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
        ++i;
    }
    return i == a.size() && b[i] == '\0';
}

const UiStrings kRuStrings{
    L"Добавить",
    L"Добавить сервер или подписку",
    L"Выход (отключить VPN)",
    L"Главная",
    L"Серверы",
    L"Маршрутизация",
    L"Настройки",

    L"Поиск сервера (гол, франк, de) или команда: ip · status · ping",
    L"Подключить",
    L"Отключить",
    L"Подключиться к серверу с минимальным пингом",
    L"Всё кроме .ru",
    L"Весь трафик",
    L"Выбранные",
    L"TUN-режим",
    L"Прокси",
    L"Kill Switch",
    L"Маршрутизация всего ПК через драйвер Wintun",
    L"Системный прокси WinINET для браузеров и приложений",
    L"Блокировка трафика вне VPN-туннеля через Windows Firewall (применяется при подключении)",
    L"Отключите VPN для изменения режима сети и Kill Switch",
    L"Kill Switch блокирует прямой обход — для .ru/выбранных приложений отключите Kill Switch или выберите «Весь трафик»",
    L"Серверы пока не добавлены",
    L"Вставьте VLESS, Hysteria2, TUIC или ссылку подписки, чтобы начать работу",
    L"По запросу ничего не найдено",
    L"Измените поисковый запрос или добавьте новый сервер",
    L"+ Добавить сервер / подписку",

    L"ВНЕШНИЙ АДРЕС",
    L"Определение IP...",
    L"Не определён",
    L"Ошибка проверки через VPN",
    L"Выбранные",
    L"Обновить внешний IP и проверить утечки",
    L"Скрыть внешний IP (режим стримера)",
    L"Показать внешний IP",
    L"DNS OK",
    L"DNS Утечка",
    L"WebRTC OK",
    L"WebRTC Утечка",

    L"Замер пинга",
    L"Обновить все",
    L"Автообновление подписок",
    L"Интервал обновления",
    L" ч",
    L"Осталось ",
    L"До ",
    L"Истекла",
    L"Обновлено подписок — ",
    L"Ошибок — ",
    L"Блокировка рекламы (AdBlock)",
    L"База рекламы geosite-category-ads-all.srs ещё не установлена. Туннель запустится без фильтрации рекламы.",
    L"По умолчанию (v2.2)",
    L"Свой DNS",
    L"IP-адреса или ссылки DoH/DoT с IP через пробел или запятую",
    L"Применить",
    L"Трафик: только TUN",
    L"Скорость",
    L"За сессию",
    L"Экспорт диагностики (.zip)",
    L"Диагностика сохранена в ",
    L"Настройки повреждены. Резервная копия settings.json сохранена. Загружены настройки по умолчанию.",
    L"Отключите VPN и дождитесь завершения обновлений.",
    L"Дождитесь завершения текущей операции.",
    L"Не удалось завершить операцию. Повторите попытку.",
    L"Активные подписки",
    L"Список серверов пуст",
    L"Добавьте VPN-конфигурацию по ссылке или подключите URL-подписку",
    L"Избранный сервер",
    L"Подключиться к этому серверу",
    L"Удалить сервер",
    L"Обновить подписку",
    L"Удалить подписку и её серверы",
    L"Трафик: ",

    L"Добавить сервер или подписку",
    L"Ссылка",
    L"Подписка",
    L"Поддерживаются vless://, hysteria2://, hy2://, tuic://, wg://, ss://, trojan://, shadowtls://, anytls:// (одна или несколько строк).",
    L"Вставьте VPN-ссылку или список серверов...",
    L"Вставить из буфера",
    L"Импортировать",
    L"Укажите URL подписки (Base64, список ссылок или Clash YAML). Поддерживается заголовок Subscription-Userinfo.",
    L"Название подписки (необязательно)",
    L"Добавить и загрузить",
    L"Буфер обмена пуст или не содержит текст.",
    L"Проверка и сохранение профилей...",
    L"Загрузка подписки...",

    L"Оформление и темы",
    L"Секретный режим Эквестрии",
    L"Пиксельный пони-компаньон",
    L"Служба Windows и автозапуск",
    L"Проверка состояния...",
    L"Состояние: ",
    L"Установить",
    L"Запустить",
    L"Перезапустить",
    L"Автоподключение до входа в систему",
    L"Автозапуск с Windows",
    L"Сворачивать в трей",
    L"Язык интерфейса",
    L"Обновления и ядра (v2.3)",
    L"Проверить обновления",
    L"Скачать и установить",
    L"Установить обновление",
    L"Установлена актуальная версия клиента v2.3",
    L"Проверка обновлений на vpn.buster.gripe...",
    L"Скачивание и проверка SHA-256...",
    L"Распаковка и проверка файлов...",
    L"Подготовка установки...",
    L"Запуск обновления и перезапуск...",
    L"Обновить",
    L"Доступно обновление v",
    L"Компоненты ядра и базы правил",
    L"Проверить",
    L"Обновить ядра",
    L"Проверка и обновление ядер...",
    L"Готов (SHA-256 OK)",
    L"Требует обновления",
    L"Отсутствует",
    L"Диагностика и журнал",
    L"Проверить конфликты",
    L"Рестарт службы",
    L"Сброс DNS / WinINET",
    L"Сброс Kill Switch",
    L"Нажмите «Проверить конфликты» для диагностики процессов, службы и правил Kill Switch.",
    L"Журнал службы (буфер 400 строк)",
    L"Автопрокрутка",
    L"Скопировать",
    L"Очистить",
    L"Вниз",
    L"Журнал пуст",
    L"Журнал очищен",

    L"✨ Секретный режим Эквестрии разблокирован!",
    L"Профиль удалён",
    L"Подписка и её серверы удалены",
    L"Нет добавленных подписок",
    L"Замер TCP-задержки всех узлов...",
    L"Замер TCP-задержки завершён.",
    L"Замер пинга завершён",
    L"Ошибка замера задержки.",
    L"Пресет маршрутизации применён.",
    L"Не удалось применить пресет маршрутизации",
    L"Запрос статуса BusterVPNService...",
    L"Служба BusterVPNService недоступна",
    L"Проверка внешнего IP, DNS и WebRTC...",
    L"Не удалось получить диагностику IP",
    L"Нет доступных профилей для Smart Connect",
    L"Не удалось проверить конфликты",
    L"Не удалось включить системный прокси WinINET; туннель остановлен",
    L"BusterVPN — Сбой туннеля",
    L"Процесс VPN-ядра аварийно завершился. Проверьте журнал.",
    L"BusterVPN — Соединение разорвано",
    L"Туннель был отключён.",
    L"BusterVPN — Ошибка подключения",
    L"Запрос прав администратора (UAC) отменён пользователем.",
    L"Не найден busterctl.exe для управления службой от имени администратора.",
    L"Память: ",
    L"Клиент",

    L"VPN активен — изменения маршрутизации применятся после переподключения.",
    L"Переподключить",
    L"Раздельное туннелирование по приложениям",
    L"Включить правила приложений",
    L"Все кроме исключений",
    L"Только выбранные через VPN",
    L"Быстрые пресеты приложений",
    L"Выбранные приложения",
    L"Список пуст. Выберите пресет выше, запущенный процесс или .exe файл.",
    L"Из запущенных",
    L"Обзор .exe",
    L"Имя процесса, например discord.exe",
    L"Добавить",
    L"Сеть и обход",
    L"Обход локальной сети (Bypass LAN)",
    L"Обход сайтов РФ (.ru / .рф)",
    L"Блокировка QUIC (UDP 443)",
    L"Пользовательские правила (домены / IP / CIDR)",
    L"youtube.com, 1.1.1.1/32 или ключевое слово...",
    L"Прямо",
    L"Прокси",
    L"Блок",
    L"+ Добавить",
    L"Пользовательских правил пока нет.",
    L"Выбор из запущенных приложений",
    L"Фильтр по названию или .exe...",
    L"Сканирование запущенных приложений...",
    L"Подходящие пользовательские процессы не найдены.",
    L"Обновить",
    L"Приложение добавлено в список",
    L"Приложение уже есть в списке",
    L"Правило маршрутизации добавлено",
    L"Введите корректный домен, IP или CIDR",
    L"Переподключение туннеля с новыми правилами...",

    L"ПОДКЛЮЧИТЬ",
    L"ПОДКЛЮЧЕНО",
    L"ПОДКЛЮЧЕНИЕ...",
    L"ОТКЛЮЧЕНИЕ...",
    L"ОШИБКА ТУННЕЛЯ",
    L"Выберите сервер",
    L"Нажмите для отключения",
    L"Готов к подключению",
    L"Wintun адаптер",
    L"WinINET реестр",
    L"Windows Firewall"
};

const UiStrings kEnStrings{
    L"Add",
    L"Add server or subscription",
    L"Quit (Disconnect VPN)",
    L"Dashboard",
    L"Servers",
    L"Routing",
    L"Settings",

    L"Search server (nl, de, us) or command: ip · status · ping",
    L"Connect",
    L"Disconnect",
    L"Connect to server with lowest TCP latency",
    L"All except .ru",
    L"All traffic",
    L"Selected apps",
    L"TUN Mode",
    L"System Proxy",
    L"Kill Switch",
    L"Route all PC traffic via Wintun virtual adapter",
    L"WinINET system proxy for browsers and apps",
    L"Block all non-VPN traffic via Windows Firewall (applied on connect)",
    L"Disconnect VPN to change network mode & Kill Switch",
    L"Kill Switch blocks direct bypass — disable Kill Switch or choose All Traffic for full access",
    L"No servers added yet",
    L"Paste a VLESS, Hysteria2, TUIC share link or subscription URL to get started",
    L"No matching servers found",
    L"Adjust your search query or add a new server",
    L"+ Add server / subscription",

    L"EXTERNAL IP",
    L"Detecting IP...",
    L"Unavailable",
    L"VPN IP check failed",
    L"Split",
    L"Refresh external IP and run leak checks",
    L"Hide external IP (streamer mode)",
    L"Show external IP",
    L"DNS OK",
    L"DNS Leak",
    L"WebRTC OK",
    L"WebRTC Leak",

    L"Ping All",
    L"Refresh all",
    L"Auto-refresh subscriptions",
    L"Refresh interval",
    L" h",
    L"Remaining ",
    L"Until ",
    L"Expired",
    L"Subscriptions updated — ",
    L"Failed — ",
    L"AdBlock",
    L"The ad list geosite-category-ads-all.srs is missing. The tunnel will run without ad filtering.",
    L"Default (v2.2)",
    L"Custom",
    L"IP addresses or IP-based DoH/DoT URLs, separated by spaces or commas",
    L"Apply",
    L"Traffic: TUN only",
    L"Speed",
    L"Session",
    L"Export diagnostics (.zip)",
    L"Diagnostics saved to ",
    L"Settings were damaged. A backup of settings.json was saved and defaults were loaded.",
    L"Disconnect VPN and wait for updates to finish.",
    L"Wait for the current operation to finish.",
    L"Could not finish the operation. Please try again.",
    L"Active Subscriptions",
    L"Server list is empty",
    L"Add a VPN share link or connect a subscription URL",
    L"Favorite server",
    L"Connect to this server",
    L"Delete server",
    L"Refresh subscription",
    L"Delete subscription and its servers",
    L"Traffic: ",

    L"Add Server or Subscription",
    L"Share Link",
    L"Subscription",
    L"Supports vless://, hysteria2://, hy2://, tuic://, wg://, ss://, trojan://, shadowtls://, anytls:// (single or multi-line).",
    L"Paste one or more VPN share links...",
    L"Paste clipboard",
    L"Import",
    L"Enter a subscription URL (Base64, link list, or Clash YAML). Supports Subscription-Userinfo header.",
    L"Subscription name (optional)",
    L"Add & Fetch",
    L"Clipboard is empty or does not contain text.",
    L"Validating and saving profiles...",
    L"Fetching subscription...",

    L"Appearance & Themes",
    L"Equestria Secret Mode",
    L"Pixel Pony Companion",
    L"Windows Service & Startup",
    L"Checking status...",
    L"Status: ",
    L"Install",
    L"Start",
    L"Restart",
    L"Auto-connect before Windows logon",
    L"Start with Windows",
    L"Minimize to tray",
    L"Interface Language",
    L"Updates & Core Engines (v2.3)",
    L"Check Updates",
    L"Download & Install",
    L"Install Update",
    L"Client v2.3 is up to date",
    L"Checking updates on vpn.buster.gripe...",
    L"Downloading and verifying SHA-256...",
    L"Extracting and verifying files...",
    L"Preparing native updater...",
    L"Applying update and restarting...",
    L"Update",
    L"Update available: v",
    L"Core binaries & routing databases",
    L"Verify",
    L"Update Cores",
    L"Verifying and updating cores...",
    L"Ready (SHA-256 OK)",
    L"Update available",
    L"Missing",
    L"Diagnostics & Service Logs",
    L"Check Conflicts",
    L"Restart Service",
    L"Flush DNS / WinINET",
    L"Reset Kill Switch",
    L"Click \"Check Conflicts\" to inspect processes, service state, and Kill Switch rules.",
    L"Service Logs (400-line buffer)",
    L"Auto-scroll",
    L"Copy",
    L"Clear",
    L"Bottom",
    L"Log buffer is empty",
    L"Logs cleared",

    L"✨ Equestria Secret Mode unlocked!",
    L"Profile deleted",
    L"Subscription and its servers deleted",
    L"No subscriptions configured",
    L"Measuring TCP latency across all servers...",
    L"TCP latency sweep finished.",
    L"Latency check complete",
    L"Latency check failed.",
    L"Routing preset applied.",
    L"Failed to apply routing preset",
    L"Querying BusterVPNService status...",
    L"BusterVPNService is unreachable",
    L"Checking external IP, DNS, and WebRTC...",
    L"Failed to fetch IP diagnostics",
    L"No server profiles available for Smart Connect",
    L"Failed to run conflict check",
    L"Failed to enable WinINET system proxy; tunnel rolled back",
    L"BusterVPN — Tunnel Error",
    L"VPN core exited unexpectedly. Check the service logs.",
    L"BusterVPN — Disconnected",
    L"The VPN tunnel was disconnected.",
    L"BusterVPN — Connection Failed",
    L"Administrator elevation (UAC) was cancelled.",
    L"busterctl.exe was not found for elevated service management.",
    L"Memory: ",
    L"Client",

    L"VPN is active — routing changes take effect after reconnecting.",
    L"Reconnect",
    L"App-Based Split Tunneling",
    L"Enable app split tunneling",
    L"All except bypass",
    L"Only selected apps",
    L"Quick app presets",
    L"Selected applications",
    L"No apps selected yet. Click a preset above, pick a running process, or browse for an .exe.",
    L"Running apps",
    L"Browse .exe",
    L"Process name, e.g. discord.exe",
    L"Add",
    L"Network & Bypass",
    L"Bypass local networks (LAN)",
    L"Bypass Russian domains (.ru / .рф)",
    L"Block QUIC (UDP 443)",
    L"Custom Rules (Domains / IP / CIDR)",
    L"youtube.com, 1.1.1.1/32, or keyword...",
    L"Direct",
    L"Proxy",
    L"Block",
    L"+ Add",
    L"No custom routing rules configured yet.",
    L"Pick a Running Application",
    L"Filter by app name or .exe...",
    L"Scanning running applications...",
    L"No matching user applications found.",
    L"Refresh",
    L"Application added to list",
    L"Application is already in the list",
    L"Routing rule added",
    L"Enter a valid domain, IP, or CIDR",
    L"Reconnecting tunnel with updated routing...",

    L"CONNECT",
    L"CONNECTED",
    L"CONNECTING...",
    L"DISCONNECTING...",
    L"TUNNEL ERROR",
    L"Select a server",
    L"Click to disconnect",
    L"Ready to connect",
    L"Wintun adapter",
    L"WinINET registry",
    L"Windows Firewall"
};

} // namespace

AppLang Localization::ParseLang(const std::string& code) {
    return EqualsAsciiCI(code, "en") ? AppLang::En : AppLang::Ru;
}

const UiStrings& Localization::Strings(AppLang lang) {
    return (lang == AppLang::En) ? kEnStrings : kRuStrings;
}

const wchar_t* Localization::ThemeName(AppLang lang, const std::string& themeId) {
    const bool en = (lang == AppLang::En);
    if (themeId == "cyber-indigo") return en ? L"Cyber Indigo" : L"Кибер-индиго";
    if (themeId == "orca") return en ? L"Orca" : L"Орка";
    if (themeId == "piglet") return en ? L"Piglet / Neon" : L"Пиглет / Неон";
    if (themeId == "purplin") return en ? L"Purplin" : L"Пёрплин";
    if (themeId == "sunset") return en ? L"Sunset" : L"Закат";
    if (themeId == "back-to-earth") return en ? L"Back to Earth" : L"Возвращение к истокам";
    if (themeId == "deep-space") return en ? L"Deep Space" : L"Глубокий космос";
    if (themeId == "unicorn-rainbow") return en ? L"Unicorn (Light)" : L"Единорог / Светлая";
    if (themeId == "sunset-shimmer") return en ? L"Sunset Shimmer" : L"Сансет Шиммер";
    if (themeId == "twilight-sparkle") return en ? L"Twilight Sparkle" : L"Твайлайт Спаркл";
    if (themeId == "rainbow-dash") return en ? L"Rainbow Dash" : L"Рэйнбоу Дэш";
    if (themeId == "applejack") return en ? L"Applejack" : L"Эпплджек";
    if (themeId == "rarity") return en ? L"Rarity" : L"Рарити";
    if (themeId == "fluttershy") return en ? L"Fluttershy" : L"Флаттершай";
    if (themeId == "pinkie-pie") return en ? L"Pinkie Pie" : L"Пинки Пай";
    if (themeId == "starlight-glimmer") return en ? L"Starlight Glimmer" : L"Старлайт Глиммер";
    if (themeId == "celestia") return en ? L"Princess Celestia" : L"Принцесса Селестия";
    if (themeId == "luna") return en ? L"Princess Luna" : L"Принцесса Луна";
    if (themeId == "cadence") return en ? L"Princess Cadance" : L"Принцесса Каденс";
    if (themeId == "trixie") return en ? L"Trixie" : L"Трикси";
    if (themeId == "dj-pon-3") return en ? L"DJ Pon-3" : L"Винил Скрэтч";
    return en ? L"Cyber Indigo" : L"Кибер-индиго";
}

std::wstring Localization::StatusLabel(AppLang lang, const std::string& status) {
    const bool en = (lang == AppLang::En);
    if (EqualsAsciiCI(status, "connected")) return en ? L"Connected" : L"Подключён";
    if (EqualsAsciiCI(status, "connecting")) return en ? L"Connecting..." : L"Подключение...";
    if (EqualsAsciiCI(status, "disconnecting")) return en ? L"Disconnecting..." : L"Отключение...";
    if (EqualsAsciiCI(status, "error") || EqualsAsciiCI(status, "faulted")) return en ? L"Error" : L"Ошибка";
    return en ? L"Disconnected" : L"Отключён";
}

std::wstring Localization::ServiceStateLabel(AppLang lang, const std::string& state) {
    const bool en = (lang == AppLang::En);
    if (EqualsAsciiCI(state, "Running")) return en ? L"Active" : L"Активна";
    if (EqualsAsciiCI(state, "Stopped")) return en ? L"Stopped" : L"Остановлена";
    if (EqualsAsciiCI(state, "StartPending")) return en ? L"Starting..." : L"Запускается...";
    if (EqualsAsciiCI(state, "StopPending")) return en ? L"Stopping..." : L"Останавливается...";
    if (EqualsAsciiCI(state, "NotInstalled")) return en ? L"Not installed" : L"Не установлена";
    return Utf8ToWide(state);
}

std::wstring Localization::FormatConflictSummary(
    AppLang lang,
    const std::vector<std::string>& conflicts,
    const std::string& svcState,
    uint32_t activeKsRules,
    uint32_t orphanedKsRules
) {
    const bool en = (lang == AppLang::En);
    std::wostringstream oss;
    if (conflicts.empty()) {
        oss << (en ? L"Conflicting processes (tailscaled.exe, ag_dns.exe): none"
                   : L"Конфликтующие процессы (tailscaled.exe, ag_dns.exe): не обнаружены");
    } else {
        oss << (en ? L"Conflicting processes detected: " : L"Обнаружены конфликтующие процессы: ");
        for (size_t i = 0; i < conflicts.size(); ++i) {
            if (i > 0) oss << L", ";
            oss << Utf8ToWide(conflicts[i]);
        }
    }
    oss << (en ? L" · Windows Service: " : L" · Служба Windows: ")
        << ServiceStateLabel(lang, svcState);
    if (activeKsRules > 0) {
        oss << (en ? L" · Active Kill Switch rules: " : L" · Активных правил Kill Switch: ")
            << activeKsRules;
    } else {
        oss << (en ? L" · Orphaned Kill Switch rules: " : L" · Зависших правил Kill Switch: ")
            << orphanedKsRules;
    }
    return oss.str();
}

std::wstring Localization::FormatCountToast(AppLang lang, const char* kind, uint32_t count) {
    const bool en = (lang == AppLang::En);
    const std::string k(kind != nullptr ? kind : "");
    if (k == "imported") {
        return (en ? L"Imported servers: " : L"Добавлено серверов: ") + std::to_wstring(count);
    }
    if (k == "sub_added") {
        return (en ? L"Subscription loaded · servers: " : L"Подписка загружена · серверов: ") + std::to_wstring(count);
    }
    if (k == "sub_updated") {
        return (en ? L"Subscription updated · servers: " : L"Подписка обновлена · серверов: ") + std::to_wstring(count);
    }
    if (k == "logs_copied") {
        if (en) {
            return L"Logs copied (" + std::to_wstring(count) + L" lines)";
        }
        return L"Логи скопированы (" + std::to_wstring(count) + L" строк)";
    }
    return (en ? L"Subscriptions updated · servers: " : L"Подписки обновлены · серверов: ") + std::to_wstring(count);
}

} // namespace BusterVPN
