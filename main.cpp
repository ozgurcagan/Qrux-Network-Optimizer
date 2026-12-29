// Qrux Network Optimizer
// Her ayarin eski degeri degismeden once kaydedilir, geri alma bu kayda doner.
// Kayit yeri: HKLM\SOFTWARE\QruxNetworkOptimizer\Backup (yazmak icin yonetici izni gerekir)

#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>

#include <algorithm>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#ifndef SERVICE_CONFIG_DELAYED_AUTO_START_INFO
#define SERVICE_CONFIG_DELAYED_AUTO_START_INFO 3
#endif

const char* const VERSION = "2.0.0";
const char* const BACKUP_KEY = "SOFTWARE\\QruxNetworkOptimizer\\Backup";
const char* const TCPIP_INTERFACES = "SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\";
const char* const DNS_FIRST = "1.1.1.1";
const char* const DNS_SECOND = "1.0.0.1";

// ---------------- EKRAN ----------------

int g_failures = 0;

void SetColor(int color) {
    std::cout.flush();
    SetConsoleTextAttribute(GetStdHandle(STD_OUTPUT_HANDLE), static_cast<WORD>(color));
}

void Report(const char* tag, int color, const std::string& text) {
    SetColor(color);
    std::cout << tag;
    SetColor(15);
    std::cout << " " << text << std::endl;
}

void Ok(const std::string& text) { Report("[TAMAM]  ", 10, text); }
void Skip(const std::string& text) { Report("[ATLANDI]", 14, text); }
void Info(const std::string& text) { Report("[BILGI]  ", 11, text); }
void Fail(const std::string& text) {
    ++g_failures;
    Report("[HATA]   ", 12, text);
}

std::string ErrorText(LSTATUS code) { return " (hata kodu " + std::to_string(code) + ")"; }

void PrintLogo() {
    SetColor(11);
    std::cout << R"(
   ____                  _       __
  / __ \_______  ___  __| |     / /___ _________
 / / / / ___/ / / / |/_/| | /| / / __ `/ ___/ _ \
/ /_/ / /  / /_/ />  <  | |/ |/ / /_/ / /  /  __/
\___\_\/   \__,_/_/|_|  |__/|__/\__,_/_/   \___/
)" << "\n";
    SetColor(15);
    std::cout << "Network Optimizer " << VERSION << "\n";
}

bool IsRunAsAdmin() {
    BOOL isAdmin = FALSE;
    PSID group = nullptr;
    SID_IDENTIFIER_AUTHORITY authority = SECURITY_NT_AUTHORITY;
    if (AllocateAndInitializeSid(&authority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                 0, 0, 0, 0, 0, 0, &group)) {
        CheckTokenMembership(nullptr, group, &isAdmin);
        FreeSid(group);
    }
    return isAdmin == TRUE;
}

// ---------------- KAYIT DEFTERI ----------------

const REGSAM VIEW = KEY_WOW64_64KEY;

LSTATUS ReadDword(const std::string& key, const std::string& name, DWORD& value) {
    DWORD size = sizeof(value);
    return RegGetValueA(HKEY_LOCAL_MACHINE, key.c_str(), name.c_str(),
                        RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, nullptr, &value, &size);
}

LSTATUS ReadString(const std::string& key, const std::string& name, std::string& value) {
    char buffer[1024] = {};
    DWORD size = sizeof(buffer);
    LSTATUS status = RegGetValueA(HKEY_LOCAL_MACHINE, key.c_str(), name.c_str(),
                                  RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, buffer, &size);
    if (status == ERROR_SUCCESS) value = buffer;
    return status;
}

LSTATUS WriteValue(const std::string& key, const std::string& name, DWORD type, const void* data, DWORD size,
                   bool* keyCreated = nullptr) {
    HKEY handle;
    DWORD disposition = 0;
    LSTATUS status = RegCreateKeyExA(HKEY_LOCAL_MACHINE, key.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                                     KEY_SET_VALUE | VIEW, nullptr, &handle, &disposition);
    if (status != ERROR_SUCCESS) return status;
    status = RegSetValueExA(handle, name.c_str(), 0, type, static_cast<const BYTE*>(data), size);
    RegCloseKey(handle);
    if (keyCreated) *keyCreated = disposition == REG_CREATED_NEW_KEY;
    return status;
}

LSTATUS WriteDword(const std::string& key, const std::string& name, DWORD value) {
    return WriteValue(key, name, REG_DWORD, &value, sizeof(value));
}

LSTATUS WriteString(const std::string& key, const std::string& name, const std::string& value) {
    return WriteValue(key, name, REG_SZ, value.c_str(), static_cast<DWORD>(value.size() + 1));
}

LSTATUS DeleteValue(const std::string& key, const std::string& name) {
    HKEY handle;
    LSTATUS status = RegOpenKeyExA(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_SET_VALUE | VIEW, &handle);
    if (status == ERROR_FILE_NOT_FOUND) return ERROR_SUCCESS;
    if (status != ERROR_SUCCESS) return status;
    status = RegDeleteValueA(handle, name.c_str());
    RegCloseKey(handle);
    return status == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : status;
}

bool KeyExists(const std::string& key) {
    HKEY handle;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_QUERY_VALUE | VIEW, &handle) != ERROR_SUCCESS)
        return false;
    RegCloseKey(handle);
    return true;
}

// Icinde baska bir sey varsa anahtara dokunmaz.
void DeleteKeyIfEmpty(const std::string& key) {
    HKEY handle;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_READ | VIEW, &handle) != ERROR_SUCCESS) return;
    DWORD subKeys = 1, values = 1;
    LSTATUS status = RegQueryInfoKeyA(handle, nullptr, nullptr, nullptr, &subKeys, nullptr, nullptr, &values,
                                      nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(handle);
    if (status == ERROR_SUCCESS && subKeys == 0 && values == 0)
        RegDeleteKeyExA(HKEY_LOCAL_MACHINE, key.c_str(), VIEW, 0);
}

std::vector<std::string> BackupNames() {
    std::vector<std::string> names;
    HKEY handle;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, BACKUP_KEY, 0, KEY_QUERY_VALUE | VIEW, &handle) != ERROR_SUCCESS)
        return names;
    char name[512];
    for (DWORD i = 0;; ++i) {
        DWORD length = sizeof(name);
        if (RegEnumValueA(handle, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        names.emplace_back(name, length);
    }
    RegCloseKey(handle);
    return names;
}

// Yedekler metin olarak tutulur. Var olan yedegin ustune yazilmaz:
// ayni secenek iki kez calistirilsa da ilk (gercek) deger korunur.
std::optional<std::string> LoadBackup(const std::string& id) {
    std::string text;
    if (ReadString(BACKUP_KEY, id, text) != ERROR_SUCCESS) return std::nullopt;
    return text;
}

bool SaveBackup(const std::string& id, const std::string& text) {
    if (LoadBackup(id)) return true;
    return WriteString(BACKUP_KEY, id, text) == ERROR_SUCCESS && LoadBackup(id) == text;
}

void DropBackup(const std::string& id) {
    DeleteValue(BACKUP_KEY, id);
    DeleteKeyIfEmpty(BACKUP_KEY);
    DeleteKeyIfEmpty("SOFTWARE\\QruxNetworkOptimizer");
}

std::optional<DWORD> ParseNumber(const std::string& text) {
    if (text.empty() || text.size() > 10 || text.find_first_not_of("0123456789") != std::string::npos)
        return std::nullopt;
    unsigned long long value = std::stoull(text);
    if (value > 0xFFFFFFFFull) return std::nullopt;
    return static_cast<DWORD>(value);
}

struct RegistrySetting {
    const char* id;
    const char* key;
    const char* name;
    DWORD newValue;
    bool hasDefault;       // false: Windows'ta bu deger normalde yoktur
    DWORD defaultValue;
    bool network;
    const char* label;
};

#define SYSTEM_PROFILE "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Multimedia\\SystemProfile"

const RegistrySetting SETTINGS[] = {
    {"reg.throttling", SYSTEM_PROFILE, "NetworkThrottlingIndex", 0xFFFFFFFF, true, 10, true,
     "Multimedya sirasinda ag siniri"},
    {"reg.qos", "SOFTWARE\\Policies\\Microsoft\\Windows\\Psched", "NonBestEffortLimit", 0, false, 0, true,
     "QoS bant genisligi payi"},
    // Microsoft belgesine gore 10'un altindaki degerler 20 sayilir, bu yuzden en dusuk etkili deger 10.
    {"reg.responsiveness", SYSTEM_PROFILE, "SystemResponsiveness", 10, true, 20, false,
     "Arka plan islerine ayrilan islemci payi"},
    {"reg.gamepriority", SYSTEM_PROFILE "\\Tasks\\Games", "Priority", 6, true, 2, false, "Oyun gorevi onceligi"},
};

std::string ShowValue(LSTATUS status, DWORD value) {
    if (status == ERROR_FILE_NOT_FOUND) return "yok";
    if (status != ERROR_SUCCESS) return "okunamadi";
    return value == 0xFFFFFFFF ? "sinirsiz" : std::to_string(value);
}

void ApplySetting(const RegistrySetting& s) {
    DWORD current = 0;
    LSTATUS status = ReadDword(s.key, s.name, current);
    if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) {
        Fail(std::string(s.label) + ": eski deger okunamadi, degistirilmedi" + ErrorText(status));
        return;
    }
    if (status == ERROR_SUCCESS && current == s.newValue) {
        Skip(std::string(s.label) + ": zaten " + ShowValue(status, current));
        return;
    }
    std::string backup = status == ERROR_SUCCESS ? std::to_string(current)
                         : KeyExists(s.key)      ? "yok"
                                                 : "anahtar-yok";
    if (!SaveBackup(s.id, backup)) {
        Fail(std::string(s.label) + ": yedek alinamadi, degistirilmedi");
        return;
    }
    const std::string before = ShowValue(status, current);
    LSTATUS written = WriteDword(s.key, s.name, s.newValue);
    DWORD after = 0;
    LSTATUS check = ReadDword(s.key, s.name, after);
    if (written == ERROR_SUCCESS && check == ERROR_SUCCESS && after == s.newValue)
        Ok(std::string(s.label) + ": " + before + " -> " + ShowValue(check, after));
    else
        Fail(std::string(s.label) + ": yazilamadi" + ErrorText(written));
}

bool RestoreSetting(const RegistrySetting& s, const std::string& backup) {
    const bool absent = backup == "yok" || backup == "anahtar-yok";
    const std::optional<DWORD> old = ParseNumber(backup);
    if (!absent && !old) {
        Fail(std::string(s.label) + ": yedek bozuk, dokunulmadi");
        return false;
    }
    LSTATUS status = absent ? DeleteValue(s.key, s.name) : WriteDword(s.key, s.name, *old);
    if (backup == "anahtar-yok") DeleteKeyIfEmpty(s.key);
    DWORD now = 0;
    LSTATUS check = ReadDword(s.key, s.name, now);
    const bool good = absent ? check == ERROR_FILE_NOT_FOUND : check == ERROR_SUCCESS && now == *old;
    if (good)
        Ok(std::string(s.label) + ": " + ShowValue(check, now));
    else
        Fail(std::string(s.label) + ": geri alinamadi" + ErrorText(status));
    return good;
}

// ---------------- KOMUT CALISTIRMA ----------------

// Tam yol kullanilir, boylece programin yanindaki ayni adli bir dosya calismaz.
DWORD RunSystemTool(const std::string& exe, const std::string& arguments, bool showOutput) {
    char systemDir[MAX_PATH];
    UINT length = GetSystemDirectoryA(systemDir, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return static_cast<DWORD>(-1);
    const std::string path = std::string(systemDir) + "\\" + exe;
    std::string command = "\"" + path + "\" " + arguments;

    STARTUPINFOA startup = {};
    startup.cb = sizeof(startup);
    HANDLE nul = INVALID_HANDLE_VALUE;
    if (!showOutput) {
        SECURITY_ATTRIBUTES inherit = {sizeof(inherit), nullptr, TRUE};
        nul = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                          OPEN_EXISTING, 0, nullptr);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = startup.hStdOutput = startup.hStdError = nul;
    }
    std::cout.flush();
    PROCESS_INFORMATION process = {};
    DWORD exitCode = static_cast<DWORD>(-1);
    if (CreateProcessA(path.c_str(), &command[0], nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup,
                       &process)) {
        if (WaitForSingleObject(process.hProcess, 60000) == WAIT_OBJECT_0)
            GetExitCodeProcess(process.hProcess, &exitCode);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    return exitCode;
}

// ---------------- DNS ----------------

struct Adapter {
    std::string guid;
    DWORD index;
    std::string name;
};

// Yalniz internete cikan (ag gecidi olan) kablolu ve Wi-Fi kartlar. VPN ve sanal kartlara dokunulmaz.
std::vector<Adapter> ConnectedAdapters() {
    std::vector<Adapter> result;
    ULONG size = 32 * 1024;
    std::vector<ULONGLONG> buffer;
    ULONG status = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 4 && status == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer.resize(size / sizeof(ULONGLONG) + 1);
        status = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS, nullptr,
                                      reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    if (status != ERROR_SUCCESS) return result;
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || !a->FirstGatewayAddress) continue;
        if (a->IfType != IF_TYPE_ETHERNET_CSMACD && a->IfType != IF_TYPE_IEEE80211) continue;
        char name[256] = {};
        WideCharToMultiByte(GetConsoleOutputCP(), 0, a->FriendlyName, -1, name, sizeof(name) - 1, nullptr, nullptr);
        result.push_back({a->AdapterName, a->IfIndex, name});
    }
    return result;
}

bool IsIpv4(const std::string& text) {
    int parts = 0;
    size_t start = 0;
    while (true) {
        size_t dot = text.find('.', start);
        std::string part = text.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
        if (part.size() > 3) return false;
        std::optional<DWORD> number = ParseNumber(part);
        if (!number || *number > 255) return false;
        ++parts;
        if (dot == std::string::npos) return parts == 4;
        start = dot + 1;
    }
}

std::vector<std::string> SplitAddresses(const std::string& text) {
    std::vector<std::string> list;
    std::string item;
    for (char c : text + ",") {
        if (c == ',' || c == ' ' || c == ';') {
            if (!item.empty()) list.push_back(item);
            item.clear();
        } else {
            item += c;
        }
    }
    return list;
}

// Windows elle girilmis DNS adreslerini burada tutar. Bos liste: DNS otomatik aliniyor.
bool ReadManualDns(const std::string& guid, std::vector<std::string>& servers) {
    std::string text;
    LSTATUS status = ReadString(TCPIP_INTERFACES + guid, "NameServer", text);
    if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) return false;
    servers = SplitAddresses(text);
    return true;
}

std::string JoinAddresses(const std::vector<std::string>& servers) {
    if (servers.empty()) return "otomatik";
    std::string text;
    for (const auto& server : servers) text += (text.empty() ? "" : ",") + server;
    return text;
}

bool SetDns(const Adapter& adapter, const std::vector<std::string>& servers) {
    const std::string index = std::to_string(adapter.index);
    if (servers.empty()) {
        RunSystemTool("netsh.exe", "interface ipv4 set dnsservers name=" + index + " source=dhcp", false);
    } else {
        RunSystemTool("netsh.exe",
                      "interface ipv4 set dnsservers name=" + index + " source=static address=" + servers[0] +
                          " validate=no",
                      false);
        for (size_t i = 1; i < servers.size(); ++i)
            RunSystemTool("netsh.exe",
                          "interface ipv4 add dnsservers name=" + index + " address=" + servers[i] +
                              " index=" + std::to_string(i + 1) + " validate=no",
                          false);
    }
    std::vector<std::string> now;
    return ReadManualDns(adapter.guid, now) && now == servers;
}

void ApplyDns() {
    const std::vector<Adapter> adapters = ConnectedAdapters();
    if (adapters.empty()) Skip("DNS: internete bagli kablolu ya da Wi-Fi karti bulunamadi");
    const std::vector<std::string> target = {DNS_FIRST, DNS_SECOND};
    for (const Adapter& adapter : adapters) {
        std::vector<std::string> old;
        if (!ReadManualDns(adapter.guid, old)) {
            Fail("DNS, " + adapter.name + ": eski ayar okunamadi, degistirilmedi");
            continue;
        }
        // Windows 11'de yalniz bu Wi-Fi agina ozel girilen DNS ayri tutulur ve kart ayarini ezer.
        std::string profile;
        if (ReadString(TCPIP_INTERFACES + adapter.guid, "ProfileNameServer", profile) == ERROR_SUCCESS &&
            !profile.empty()) {
            Skip("DNS, " + adapter.name + ": bu aga ozel DNS girilmis, dokunulmadi");
            continue;
        }
        if (old == target) {
            Skip("DNS, " + adapter.name + ": zaten " + JoinAddresses(target));
            continue;
        }
        if (!SaveBackup("dns." + adapter.guid, JoinAddresses(old))) {
            Fail("DNS, " + adapter.name + ": yedek alinamadi, degistirilmedi");
            continue;
        }
        if (SetDns(adapter, target))
            Ok("DNS, " + adapter.name + ": " + JoinAddresses(old) + " -> " + JoinAddresses(target));
        else
            Fail("DNS, " + adapter.name + ": degistirilemedi");
    }
}

bool RestoreDns(const std::string& guid, const std::string& backup) {
    std::vector<std::string> servers;
    if (backup != "otomatik") {
        servers = SplitAddresses(backup);
        if (servers.empty() || !std::all_of(servers.begin(), servers.end(), IsIpv4)) {
            Fail("DNS: yedek bozuk, dokunulmadi");
            return false;
        }
    }
    for (const Adapter& adapter : ConnectedAdapters()) {
        if (adapter.guid != guid) continue;
        if (SetDns(adapter, servers)) {
            Ok("DNS, " + adapter.name + ": " + JoinAddresses(servers));
            return true;
        }
        Fail("DNS, " + adapter.name + ": geri alinamadi");
        return false;
    }
    Fail("DNS: degistirilen ag karti su an bagli degil. Baglanip geri almayi yeniden calistir, yedek duruyor");
    return false;
}

void FlushDnsCache() {
    if (RunSystemTool("ipconfig.exe", "/flushdns", false) == 0)
        Ok("DNS onbellegi temizlendi");
    else
        Fail("DNS onbellegi temizlenemedi");
}

// ---------------- SERVISLER ----------------

struct ServiceInfo {
    const char* name;
    const char* label;
    bool defaultDelayed;
};

const ServiceInfo SERVICES[] = {
    {"DiagTrack", "Telemetri servisi (DiagTrack)", false},
    {"WSearch", "Windows arama dizini (WSearch)", true},
};

struct ServiceHandle {
    SC_HANDLE handle;
    explicit ServiceHandle(SC_HANDLE h) : handle(h) {}
    ~ServiceHandle() { if (handle) CloseServiceHandle(handle); }
    ServiceHandle(const ServiceHandle&) = delete;
    ServiceHandle& operator=(const ServiceHandle&) = delete;
    operator SC_HANDLE() const { return handle; }
};

struct ServiceState {
    DWORD startType = 0;
    bool delayed = false;
    bool running = false;
};

bool ReadService(SC_HANDLE service, ServiceState& state) {
    DWORD needed = 0;
    QueryServiceConfigA(service, nullptr, 0, &needed);
    if (needed == 0) return false;
    std::vector<ULONGLONG> buffer(needed / sizeof(ULONGLONG) + 1);
    auto* config = reinterpret_cast<QUERY_SERVICE_CONFIGA*>(buffer.data());
    if (!QueryServiceConfigA(service, config, needed, &needed)) return false;
    state.startType = config->dwStartType;

    SERVICE_DELAYED_AUTO_START_INFO delayed = {};
    state.delayed = QueryServiceConfig2A(service, SERVICE_CONFIG_DELAYED_AUTO_START_INFO,
                                         reinterpret_cast<BYTE*>(&delayed), sizeof(delayed), &needed) &&
                    delayed.fDelayedAutostart;

    SERVICE_STATUS status = {};
    if (!QueryServiceStatus(service, &status)) return false;
    state.running = status.dwCurrentState == SERVICE_RUNNING || status.dwCurrentState == SERVICE_START_PENDING;
    return true;
}

bool WaitForState(SC_HANDLE service, DWORD wanted) {
    SERVICE_STATUS status = {};
    for (int i = 0; i < 60; ++i) {
        if (!QueryServiceStatus(service, &status)) return false;
        if (status.dwCurrentState == wanted) return true;
        Sleep(500);
    }
    return false;
}

bool SetStartType(SC_HANDLE service, DWORD startType, bool delayed) {
    if (!ChangeServiceConfigA(service, SERVICE_NO_CHANGE, startType, SERVICE_NO_CHANGE, nullptr, nullptr, nullptr,
                              nullptr, nullptr, nullptr, nullptr))
        return false;
    if (startType == SERVICE_AUTO_START) {
        SERVICE_DELAYED_AUTO_START_INFO info = {delayed ? TRUE : FALSE};
        ChangeServiceConfig2A(service, SERVICE_CONFIG_DELAYED_AUTO_START_INFO, &info);
    }
    ServiceState now;
    return ReadService(service, now) && now.startType == startType &&
           (startType != SERVICE_AUTO_START || now.delayed == delayed);
}

const DWORD SERVICE_RIGHTS = SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG | SERVICE_QUERY_STATUS | SERVICE_START |
                             SERVICE_STOP;

std::string EncodeService(const ServiceState& s) {
    return std::to_string(s.startType) + "," + (s.delayed ? "1" : "0") + "," + (s.running ? "1" : "0");
}

void ApplyService(const ServiceInfo& info) {
    ServiceHandle manager(OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT));
    ServiceHandle service(manager ? OpenServiceA(manager, info.name, SERVICE_RIGHTS) : nullptr);
    if (!service) {
        const DWORD error = GetLastError();
        if (error == ERROR_SERVICE_DOES_NOT_EXIST)
            Skip(std::string(info.label) + ": bu bilgisayarda yok");
        else
            Fail(std::string(info.label) + ": acilamadi" + ErrorText(static_cast<LSTATUS>(error)));
        return;
    }
    ServiceState old;
    if (!ReadService(service, old)) {
        Fail(std::string(info.label) + ": durumu okunamadi, degistirilmedi");
        return;
    }
    if (old.startType == SERVICE_DISABLED && !old.running) {
        Skip(std::string(info.label) + ": zaten kapali");
        return;
    }
    if (!SaveBackup(std::string("svc.") + info.name, EncodeService(old))) {
        Fail(std::string(info.label) + ": yedek alinamadi, degistirilmedi");
        return;
    }
    if (!SetStartType(service, SERVICE_DISABLED, false)) {
        Fail(std::string(info.label) + ": kapatilamadi");
        return;
    }
    SERVICE_STATUS status = {};
    if (old.running) ControlService(service, SERVICE_CONTROL_STOP, &status);
    if (WaitForState(service, SERVICE_STOPPED))
        Ok(std::string(info.label) + ": kapatildi");
    else
        Info(std::string(info.label) + ": acilisi kapatildi, simdi durmadi. Yeniden baslatinca kapali kalir");
}

bool RestoreService(const ServiceInfo& info, const std::string& backup) {
    const std::vector<std::string> parts = SplitAddresses(backup);
    const std::optional<DWORD> startType = parts.size() == 3 ? ParseNumber(parts[0]) : std::nullopt;
    if (!startType || *startType < SERVICE_AUTO_START || *startType > SERVICE_DISABLED) {
        Fail(std::string(info.label) + ": yedek bozuk, dokunulmadi");
        return false;
    }
    ServiceHandle manager(OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT));
    ServiceHandle service(manager ? OpenServiceA(manager, info.name, SERVICE_RIGHTS) : nullptr);
    if (!service || !SetStartType(service, *startType, parts[1] == "1")) {
        Fail(std::string(info.label) + ": geri alinamadi");
        return false;
    }
    if (parts[2] == "1") {
        StartServiceA(service, 0, nullptr);
        if (!WaitForState(service, SERVICE_RUNNING)) {
            Fail(std::string(info.label) + ": ayari geri alindi ama baslatilamadi. Bilgisayari yeniden baslat");
            return false;
        }
    }
    Ok(std::string(info.label) + ": eski durumuna dondu");
    return true;
}

// ---------------- MENU ISLEMLERI ----------------

bool Summary(const char* what) {
    std::cout << "\n";
    if (g_failures == 0)
        Ok(std::string(what) + " bitti, hata yok");
    else
        Fail(std::string(what) + " bitti, yukaridaki hatalara bak");
    return g_failures == 0;
}

bool ApplyNetwork() {
    g_failures = 0;
    std::cout << "\n";
    for (const auto& setting : SETTINGS)
        if (setting.network) ApplySetting(setting);
    ApplyDns();
    FlushDnsCache();
    return Summary("Ag ayarlari");
}

bool ApplySystem() {
    g_failures = 0;
    std::cout << "\n";
    for (const auto& setting : SETTINGS)
        if (!setting.network) ApplySetting(setting);
    for (const auto& service : SERVICES) ApplyService(service);
    return Summary("Sistem ayarlari");
}

bool Undo() {
    g_failures = 0;
    std::cout << "\n";
    const std::vector<std::string> names = BackupNames();
    if (names.empty()) {
        Skip("Yedek yok, geri alinacak bir sey bulunamadi");
        return true;
    }
    for (const std::string& id : names) {
        const std::optional<std::string> backup = LoadBackup(id);
        if (!backup) continue;
        bool done = false;
        for (const auto& setting : SETTINGS)
            if (id == setting.id) done = RestoreSetting(setting, *backup);
        for (const auto& service : SERVICES)
            if (id == std::string("svc.") + service.name) done = RestoreService(service, *backup);
        if (id.rfind("dns.", 0) == 0) done = RestoreDns(id.substr(4), *backup);
        if (done) DropBackup(id);  // Basarisiz olanin yedegi kalir, yeniden denenebilir.
    }
    return Summary("Geri alma");
}

// 1.x surumleri yedek almiyordu. O surumu kullananlar icin Windows'un kendi degerleri.
bool WindowsDefaults() {
    g_failures = 0;
    std::cout << "\n";
    for (const auto& setting : SETTINGS)
        if (RestoreSetting(setting, setting.hasDefault ? std::to_string(setting.defaultValue) : "anahtar-yok"))
            DropBackup(setting.id);
    if (KeyExists("SOFTWARE\\MSMQ\\Parameters") && DeleteValue("SOFTWARE\\MSMQ\\Parameters", "TCPNoDelay") != ERROR_SUCCESS)
        Fail("Eski surumun MSMQ ayari silinemedi");
    for (const auto& service : SERVICES) {
        ServiceHandle manager(OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT));
        ServiceHandle handle(manager ? OpenServiceA(manager, service.name, SERVICE_QUERY_STATUS) : nullptr);
        if (!handle) {
            Skip(std::string(service.label) + ": bu bilgisayarda yok");
            continue;
        }
        ServiceState wanted;
        wanted.startType = SERVICE_AUTO_START;
        wanted.delayed = service.defaultDelayed;
        wanted.running = true;
        if (RestoreService(service, EncodeService(wanted))) DropBackup(std::string("svc.") + service.name);
    }
    for (const Adapter& adapter : ConnectedAdapters())
        if (RestoreDns(adapter.guid, "otomatik")) DropBackup("dns." + adapter.guid);
    return Summary("Windows varsayilanlarina donus");
}

void ShowStatus() {
    std::cout << "\nSu anki degerler:\n";
    for (const auto& setting : SETTINGS) {
        DWORD value = 0;
        LSTATUS status = ReadDword(setting.key, setting.name, value);
        Info(std::string(setting.label) + ": " + ShowValue(status, value));
    }
    ServiceHandle manager(OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT));
    for (const auto& service : SERVICES) {
        ServiceHandle handle(manager ? OpenServiceA(manager, service.name, SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS)
                                     : nullptr);
        ServiceState state;
        if (!handle || !ReadService(handle, state)) {
            Info(std::string(service.label) + ": yok ya da okunamadi");
            continue;
        }
        Info(std::string(service.label) + ": " + (state.running ? "calisiyor" : "durmus") +
             (state.startType == SERVICE_DISABLED ? ", acilisi kapali" : ""));
    }
    for (const Adapter& adapter : ConnectedAdapters()) {
        std::vector<std::string> servers;
        if (ReadManualDns(adapter.guid, servers)) Info("DNS, " + adapter.name + ": " + JoinAddresses(servers));
    }
    std::cout << "Yedekteki ayar sayisi: " << BackupNames().size() << std::endl;
}

void PingTest() {
    std::cout << "\n1.1.1.1 adresine 5 ping atiliyor...\n";
    RunSystemTool("ping.exe", "1.1.1.1 -n 5", true);
}

void Pause() {
    std::cout << "\nDevam etmek icin Enter'a bas...";
    std::cin.clear();
    std::string line;
    std::getline(std::cin, line);
}

void Help() {
    std::cout << "Kullanim: QruxNetworkOptimizer.exe [secenek]\n"
                 "  --network    ag ayarlarini degistir\n"
                 "  --system     sistem ayarlarini degistir\n"
                 "  --undo       yedekteki eski ayarlara don\n"
                 "  --defaults   Windows varsayilanlarina don (1.x kullananlar icin)\n"
                 "  --status     su anki degerleri goster\n"
                 "Secenek verilmezse menu acilir. Hata olursa cikis kodu 1 olur.\n";
}

int main(int argc, char** argv) {
    const std::string option = argc > 1 ? argv[1] : "";
    const bool known = option.empty() || option == "--network" || option == "--system" || option == "--undo" ||
                       option == "--defaults" || option == "--status";
    if (!known || argc > 2) {
        Help();
        return option == "--help" ? 0 : 2;
    }
    if (option == "--status") {
        ShowStatus();
        return 0;
    }
    if (!IsRunAsAdmin()) {
        Fail("Programi sag tikla, 'Yonetici olarak calistir' ile ac");
        if (option.empty()) Pause();
        return 1;
    }
    if (option == "--network") return ApplyNetwork() ? 0 : 1;
    if (option == "--system") return ApplySystem() ? 0 : 1;
    if (option == "--undo") return Undo() ? 0 : 1;
    if (option == "--defaults") return WindowsDefaults() ? 0 : 1;

    SetConsoleTitleA("Qrux Network Optimizer");
    while (true) {
        PrintLogo();
        std::cout << "--------------------------------------------------\n"
                     "[1] Ag ayarlarini degistir\n"
                     "[2] Sistem ayarlarini degistir\n"
                     "[3] Ping testi\n"
                     "[4] Geri al (yedekteki eski ayarlara don)\n"
                     "[5] Windows varsayilanlarina don (1.x kullandiysan)\n"
                     "[6] Su anki degerleri goster\n"
                     "[0] Cikis\n"
                     "--------------------------------------------------\n"
                     "Secimin: "
                  << std::flush;
        std::string choice;
        if (!std::getline(std::cin, choice) || choice == "0") return 0;
        if (choice == "1") ApplyNetwork();
        else if (choice == "2") ApplySystem();
        else if (choice == "3") PingTest();
        else if (choice == "4") Undo();
        else if (choice == "5") {
            std::cout << "Elle girdigin DNS adresleri de silinir. Devam edilsin mi? (e/h): " << std::flush;
            std::string answer;
            std::getline(std::cin, answer);
            if (answer != "e" && answer != "E") continue;
            WindowsDefaults();
        }
        else if (choice == "6") ShowStatus();
        else continue;
        Pause();
    }
}
