// Ayarlari okuyan, yedekleyen, degistiren ve geri alan kisim. Ekranla ilgisi yoktur.
// Yedek yeri: HKLM\SOFTWARE\QruxNetworkOptimizer\Backup (yazmak icin yonetici izni gerekir)

#include "core.h"

#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <icmpapi.h>

#include <algorithm>
#include <optional>

#ifndef SERVICE_CONFIG_DELAYED_AUTO_START_INFO
#define SERVICE_CONFIG_DELAYED_AUTO_START_INFO 3
#endif

bool g_turkish = true;

const char* T(const char* turkish, const char* english) { return g_turkish ? turkish : english; }

namespace {

const char* const BACKUP_KEY = "SOFTWARE\\QruxNetworkOptimizer\\Backup";
const char* const TCPIP_INTERFACES = "SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\";
const std::vector<std::string> FAST_DNS = {"1.1.1.1", "1.0.0.1"};

std::string ErrorText(LSTATUS code) {
    return std::string(T(" (hata kodu ", " (error code ")) + std::to_string(code) + ")";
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

// ---------------- KOMUT CALISTIRMA ----------------

// Tam yol kullanilir, boylece programin yanindaki ayni adli bir dosya calismaz.
DWORD RunSystemTool(const std::string& exe, const std::string& arguments) {
    char systemDir[MAX_PATH];
    UINT length = GetSystemDirectoryA(systemDir, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return static_cast<DWORD>(-1);
    const std::string path = std::string(systemDir) + "\\" + exe;
    std::string command = "\"" + path + "\" " + arguments;
    STARTUPINFOA startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {};
    DWORD exitCode = static_cast<DWORD>(-1);
    if (CreateProcessA(path.c_str(), &command[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                       &process)) {
        if (WaitForSingleObject(process.hProcess, 60000) == WAIT_OBJECT_0)
            GetExitCodeProcess(process.hProcess, &exitCode);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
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
        WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1, name, sizeof(name) - 1, nullptr, nullptr);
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

// Yedekte ve komut satirinda ayni metin kullanilir.
std::string JoinAddresses(const std::vector<std::string>& servers) {
    if (servers.empty()) return "otomatik";
    std::string text;
    for (const auto& server : servers) text += (text.empty() ? "" : ",") + server;
    return text;
}

bool SetDns(const Adapter& adapter, const std::vector<std::string>& servers) {
    const std::string index = std::to_string(adapter.index);
    if (servers.empty()) {
        RunSystemTool("netsh.exe", "interface ipv4 set dnsservers name=" + index + " source=dhcp");
    } else {
        RunSystemTool("netsh.exe",
                      "interface ipv4 set dnsservers name=" + index + " source=static address=" + servers[0] +
                          " validate=no");
        for (size_t i = 1; i < servers.size(); ++i)
            RunSystemTool("netsh.exe",
                          "interface ipv4 add dnsservers name=" + index + " address=" + servers[i] +
                              " index=" + std::to_string(i + 1) + " validate=no");
    }
    std::vector<std::string> now;
    return ReadManualDns(adapter.guid, now) && now == servers;
}


struct RegistrySetting {
    Item item;
    const char* id;
    const char* key;
    const char* name;
    DWORD newValue;
    bool hasDefault;  // false: Windows'ta bu deger normalde yoktur
    DWORD defaultValue;
};

#define SYSTEM_PROFILE "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Multimedia\\SystemProfile"

const RegistrySetting SETTINGS[] = {
    {Item::Throttling, "reg.throttling", SYSTEM_PROFILE, "NetworkThrottlingIndex", 0xFFFFFFFF, true, 10},
    {Item::Qos, "reg.qos", "SOFTWARE\\Policies\\Microsoft\\Windows\\Psched", "NonBestEffortLimit", 0, false, 0},
    // Microsoft belgesine gore 10'un altindaki degerler 20 sayilir, bu yuzden en dusuk etkili deger 10.
    {Item::Responsiveness, "reg.responsiveness", SYSTEM_PROFILE, "SystemResponsiveness", 10, true, 20},
    {Item::GamePriority, "reg.gamepriority", SYSTEM_PROFILE "\\Tasks\\Games", "Priority", 6, true, 2},
};

struct ServiceSetting {
    Item item;
    const char* name;
    bool defaultDelayed;
};

const ServiceSetting SERVICES[] = {
    {Item::Telemetry, "DiagTrack", false},
    {Item::Search, "WSearch", true},
};

const RegistrySetting* FindSetting(Item item) {
    for (const auto& s : SETTINGS)
        if (s.item == item) return &s;
    return nullptr;
}

const ServiceSetting* FindService(Item item) {
    for (const auto& s : SERVICES)
        if (s.item == item) return &s;
    return nullptr;
}

Result Make(Outcome outcome, const std::string& text) { return {outcome, text}; }

std::string ShowValue(const RegistrySetting& s, LSTATUS status, DWORD value) {
    if (status == ERROR_FILE_NOT_FOUND) return T("ayarlanmamış", "not set");
    if (status != ERROR_SUCCESS) return T("okunamadı", "unreadable");
    if (value == 0xFFFFFFFF) return T("sınırsız", "no limit");
    const std::string number = std::to_string(value);
    if (s.item == Item::Throttling) return number + T(" paket/ms", " packets/ms");
    if (s.item == Item::GamePriority) return number + " / 8";
    return g_turkish ? "%" + number : number + "%";
}

std::string ShowDns(const std::vector<std::string>& servers) {
    return servers.empty() ? T("otomatik", "automatic") : JoinAddresses(servers);
}

std::string Changed(const std::string& before, const std::string& after) {
    return T("önce ", "was ") + before + T(", şimdi ", ", now ") + after;
}

Result NoBackup() { return Make(Outcome::Failed, T("Yedek alınamadı, değiştirilmedi", "Backup failed, nothing changed")); }
Result BadBackup() { return Make(Outcome::Failed, T("Yedek bozuk, dokunulmadı", "Backup is damaged, left alone")); }

// ---------------- KAYIT DEFTERI AYARLARI ----------------

Result ApplySetting(const RegistrySetting& s) {
    DWORD current = 0;
    LSTATUS status = ReadDword(s.key, s.name, current);
    if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND)
        return Make(Outcome::Failed, T("Eski değer okunamadı, değiştirilmedi", "Old value unreadable, nothing changed") +
                                         ErrorText(status));
    if (status == ERROR_SUCCESS && current == s.newValue)
        return Make(Outcome::Skipped, std::string(T("Zaten ", "Already ")) + ShowValue(s, status, current));
    const std::string backup = status == ERROR_SUCCESS ? std::to_string(current)
                               : KeyExists(s.key)      ? "yok"
                                                       : "anahtar-yok";
    if (!SaveBackup(s.id, backup)) return NoBackup();
    const std::string before = ShowValue(s, status, current);
    LSTATUS written = WriteDword(s.key, s.name, s.newValue);
    DWORD after = 0;
    LSTATUS check = ReadDword(s.key, s.name, after);
    if (written == ERROR_SUCCESS && check == ERROR_SUCCESS && after == s.newValue)
        return Make(Outcome::Done, Changed(before, ShowValue(s, check, after)));
    if (check == status && after == current) DropBackup(s.id);  // hic degismediyse yedege gerek yok
    return Make(Outcome::Failed, T("Yazılamadı", "Could not be written") + ErrorText(written));
}

Result RestoreSetting(const RegistrySetting& s, const std::string& backup) {
    const bool absent = backup == "yok" || backup == "anahtar-yok";
    const std::optional<DWORD> old = ParseNumber(backup);
    if (!absent && !old) return BadBackup();
    LSTATUS status = absent ? DeleteValue(s.key, s.name) : WriteDword(s.key, s.name, *old);
    if (backup == "anahtar-yok") DeleteKeyIfEmpty(s.key);
    DWORD now = 0;
    LSTATUS check = ReadDword(s.key, s.name, now);
    const bool good = absent ? check == ERROR_FILE_NOT_FOUND : check == ERROR_SUCCESS && now == *old;
    if (!good) return Make(Outcome::Failed, T("Geri alınamadı", "Could not be restored") + ErrorText(status));
    return Make(Outcome::Done, std::string(T("Geri alındı: ", "Restored: ")) + ShowValue(s, check, now));
}

// ---------------- DNS AYARI ----------------

// Windows 11'de yalniz bir Wi-Fi agina ozel girilen DNS ayri tutulur ve kart ayarini ezer.
bool HasProfileDns(const Adapter& adapter) {
    std::string text;
    return ReadString(TCPIP_INTERFACES + adapter.guid, "ProfileNameServer", text) == ERROR_SUCCESS && !text.empty();
}

Result ApplyDns() {
    const std::vector<Adapter> adapters = ConnectedAdapters();
    if (adapters.empty())
        return Make(Outcome::Skipped, T("Bağlı kablolu ya da Wi-Fi kartı yok", "No connected wired or Wi-Fi adapter"));
    bool changed = false;
    std::string text;
    Outcome outcome = Outcome::Skipped;
    for (const Adapter& adapter : adapters) {
        std::vector<std::string> old;
        std::string line = adapter.name + ": ";
        if (!ReadManualDns(adapter.guid, old)) {
            outcome = Outcome::Failed;
            line += T("eski ayar okunamadı, değiştirilmedi", "old setting unreadable, nothing changed");
        } else if (HasProfileDns(adapter)) {
            line += T("bu ağa özel DNS girilmiş, dokunulmadı", "this network has its own DNS, left alone");
        } else if (old == FAST_DNS) {
            line += T("zaten ", "already ") + ShowDns(old);
        } else if (!SaveBackup("dns." + adapter.guid, JoinAddresses(old))) {
            outcome = Outcome::Failed;
            line += T("yedek alınamadı, değiştirilmedi", "backup failed, nothing changed");
        } else if (SetDns(adapter, FAST_DNS)) {
            changed = true;
            line += Changed(ShowDns(old), ShowDns(FAST_DNS));
        } else {
            outcome = Outcome::Failed;
            line += T("değiştirilemedi", "could not be changed");
            std::vector<std::string> now;  // hic degismediyse yedege gerek yok
            if (ReadManualDns(adapter.guid, now) && now == old) DropBackup("dns." + adapter.guid);
        }
        text += (text.empty() ? "" : "; ") + line;
    }
    if (changed) {
        if (outcome != Outcome::Failed) outcome = Outcome::Done;
        RunSystemTool("ipconfig.exe", "/flushdns");
    }
    return Make(outcome, text);
}

Result RestoreDns(const std::string& guid, const std::string& backup) {
    std::vector<std::string> servers;
    if (backup != "otomatik") {
        servers = SplitAddresses(backup);
        if (servers.empty() || !std::all_of(servers.begin(), servers.end(), IsIpv4)) return BadBackup();
    }
    for (const Adapter& adapter : ConnectedAdapters()) {
        if (adapter.guid != guid) continue;
        if (SetDns(adapter, servers)) {
            RunSystemTool("ipconfig.exe", "/flushdns");
            return Make(Outcome::Done, adapter.name + ": " + ShowDns(servers));
        }
        return Make(Outcome::Failed, adapter.name + ": " + T("geri alınamadı", "could not be restored"));
    }
    return Make(Outcome::Failed, T("Değiştirilen ağ kartı şu an bağlı değil. Bağlanıp yeniden dene, yedek duruyor",
                                   "The changed adapter is not connected. Connect it and try again, the backup is kept"));
}

// ---------------- SERVISLER ----------------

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


Result ApplyService(const ServiceSetting& s) {
    ServiceHandle manager(OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT));
    ServiceHandle service(manager ? OpenServiceA(manager, s.name, SERVICE_RIGHTS) : nullptr);
    if (!service) {
        const DWORD error = GetLastError();
        if (error == ERROR_SERVICE_DOES_NOT_EXIST)
            return Make(Outcome::Skipped, T("Bu bilgisayarda yok", "Not on this computer"));
        return Make(Outcome::Failed, T("Servis açılamadı", "Service could not be opened") +
                                         ErrorText(static_cast<LSTATUS>(error)));
    }
    ServiceState old;
    if (!ReadService(service, old))
        return Make(Outcome::Failed, T("Durumu okunamadı, değiştirilmedi", "State unreadable, nothing changed"));
    if (old.startType == SERVICE_DISABLED && !old.running)
        return Make(Outcome::Skipped, T("Zaten kapalı", "Already off"));
    if (!SaveBackup(std::string("svc.") + s.name, EncodeService(old))) return NoBackup();
    if (!SetStartType(service, SERVICE_DISABLED, false))
        return Make(Outcome::Failed, T("Kapatılamadı", "Could not be turned off"));
    SERVICE_STATUS status = {};
    if (old.running) ControlService(service, SERVICE_CONTROL_STOP, &status);
    if (WaitForState(service, SERVICE_STOPPED)) return Make(Outcome::Done, T("Kapatıldı", "Turned off"));
    return Make(Outcome::Done, T("Şimdi durmadı, yeniden başlatınca kapalı kalır", "Still running, stays off after a restart"));
}

Result RestoreService(const ServiceSetting& s, const std::string& backup) {
    const std::vector<std::string> parts = SplitAddresses(backup);
    const std::optional<DWORD> startType = parts.size() == 3 ? ParseNumber(parts[0]) : std::nullopt;
    if (!startType || *startType < SERVICE_AUTO_START || *startType > SERVICE_DISABLED) return BadBackup();
    ServiceHandle manager(OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT));
    ServiceHandle service(manager ? OpenServiceA(manager, s.name, SERVICE_RIGHTS) : nullptr);
    if (!service || !SetStartType(service, *startType, parts[1] == "1"))
        return Make(Outcome::Failed, T("Geri alınamadı", "Could not be restored"));
    if (parts[2] == "1") {
        StartServiceA(service, 0, nullptr);
        if (!WaitForState(service, SERVICE_RUNNING))
            return Make(Outcome::Failed, T("Ayarı geri alındı ama başlatılamadı. Bilgisayarı yeniden başlat",
                                           "Setting restored but it did not start. Restart the computer"));
    }
    return Make(Outcome::Done, T("Eski durumuna döndü", "Back to how it was"));
}

bool IsDnsBackup(const std::string& id) { return id.rfind("dns.", 0) == 0; }

Result KeepOrDrop(const std::string& id, const Result& result) {
    if (result.outcome == Outcome::Done) DropBackup(id);  // Basarisiz olanin yedegi kalir, yeniden denenebilir.
    return result;
}

// Birden cok ag kartinin sonucunu tek satirda toplar.
Result Merge(const std::vector<Result>& results) {
    if (results.empty()) return Make(Outcome::Skipped, T("Yedek yok", "No backup"));
    Result merged = results.front();
    for (size_t i = 1; i < results.size(); ++i) {
        merged.text += "; " + results[i].text;
        if (results[i].outcome == Outcome::Failed) merged.outcome = Outcome::Failed;
    }
    return merged;
}

}  // namespace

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

// ---------------- DISARIYA ACILAN ISLEMLER ----------------

const std::vector<Item>& AllItems() {
    static const std::vector<Item> items = {Item::Throttling, Item::Qos, Item::Dns, Item::Responsiveness,
                                            Item::GamePriority, Item::Telemetry, Item::Search};
    return items;
}

bool IsNetworkItem(Item item) { return item == Item::Throttling || item == Item::Qos || item == Item::Dns; }

std::string ItemTitle(Item item) {
    switch (item) {
        case Item::Throttling: return T("Medya sırasında ağ sınırını kaldır", "Remove the network limit during media");
        case Item::Qos: return T("Ayrılmış bant genişliğini sıfırla", "Release reserved bandwidth");
        case Item::Dns: return T("Cloudflare DNS kullan", "Use Cloudflare DNS");
        case Item::Responsiveness: return T("Arka plana ayrılan işlemciyi azalt", "Reserve less CPU for background work");
        case Item::GamePriority: return T("Oyun görevinin önceliğini yükselt", "Raise game task priority");
        case Item::Telemetry: return T("Telemetri servisini kapat", "Turn off the telemetry service");
        case Item::Search: return T("Arama dizinini kapat", "Turn off the search index");
    }
    return "";
}

std::string ItemDescription(Item item) {
    switch (item) {
        case Item::Throttling:
            return T("Windows ses ya da video çalarken ağ trafiğini kısar. Bu sınır kalkar.",
                     "Windows slows network traffic while sound or video plays. This lifts that limit.");
        case Item::Qos:
            return T("Öncelikli trafiğe pay ayrılmaz. Çoğu ev ağında fark yaratmaz.",
                     "Nothing is set aside for priority traffic. Most home networks see no difference.");
        case Item::Dns:
            return T("Site adresleri 1.1.1.1 üzerinden bulunur. Oyun içi ping'i değiştirmez.",
                     "Looks up site names through 1.1.1.1. It does not change in-game ping.");
        case Item::Responsiveness:
            return T("Arka plana ayrılan pay yüzde 20'den 10'a iner.",
                     "The share kept for background work drops from 20 to 10 percent.");
        case Item::GamePriority:
            return T("Kendini oyun görevi olarak tanıtan programlar öne alınır.",
                     "Programs that register as a game task are scheduled first.");
        case Item::Telemetry:
            return T("Windows'un kullanım verisi gönderen DiagTrack servisi durur.",
                     "Stops DiagTrack, the service that sends Windows usage data.");
        case Item::Search:
            return T("WSearch durur. Başlat ve Dosya Gezgini'nde arama yavaşlar.",
                     "Stops WSearch. Search in Start and File Explorer gets slower.");
    }
    return "";
}

ItemState ReadItem(Item item) {
    ItemState state;
    if (const RegistrySetting* s = FindSetting(item)) {
        DWORD value = 0;
        LSTATUS status = ReadDword(s->key, s->name, value);
        state.value = ShowValue(*s, status, value);
        state.applied = status == ERROR_SUCCESS && value == s->newValue;
        state.hasBackup = LoadBackup(s->id).has_value();
        return state;
    }
    if (const ServiceSetting* s = FindService(item)) {
        ServiceHandle manager(OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT));
        ServiceHandle handle(manager ? OpenServiceA(manager, s->name, SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS)
                                     : nullptr);
        ServiceState service;
        state.hasBackup = LoadBackup(std::string("svc.") + s->name).has_value();
        if (!handle || !ReadService(handle, service)) {
            state.available = false;
            state.value = T("bu bilgisayarda yok", "not on this computer");
            return state;
        }
        state.applied = service.startType == SERVICE_DISABLED;
        state.value = service.running ? T("çalışıyor", "running") : state.applied ? T("kapalı", "off") : T("durmuş", "stopped");
        return state;
    }
    const std::vector<Adapter> adapters = ConnectedAdapters();
    for (const std::string& id : BackupNames()) state.hasBackup = state.hasBackup || IsDnsBackup(id);
    state.available = !adapters.empty() || state.hasBackup;
    state.applied = !adapters.empty();
    for (const Adapter& adapter : adapters) {
        std::vector<std::string> servers;
        const bool readable = ReadManualDns(adapter.guid, servers);
        if (!readable || servers != FAST_DNS) state.applied = false;
        const std::string text = readable ? ShowDns(servers) : T("okunamadı", "unreadable");
        state.value += (state.value.empty() ? "" : "; ") + (adapters.size() > 1 ? adapter.name + ": " : "") + text;
    }
    if (adapters.empty()) state.value = T("bağlı kart yok", "no connected adapter");
    return state;
}

Result ApplyItem(Item item) {
    if (const RegistrySetting* s = FindSetting(item)) return ApplySetting(*s);
    if (const ServiceSetting* s = FindService(item)) return ApplyService(*s);
    return ApplyDns();
}

Result RestoreItem(Item item) {
    std::vector<Result> results;
    for (const std::string& id : BackupNames()) {
        const std::optional<std::string> backup = LoadBackup(id);
        if (!backup) continue;
        const RegistrySetting* setting = FindSetting(item);
        const ServiceSetting* service = FindService(item);
        if (setting && id == setting->id) results.push_back(KeepOrDrop(id, RestoreSetting(*setting, *backup)));
        if (service && id == std::string("svc.") + service->name)
            results.push_back(KeepOrDrop(id, RestoreService(*service, *backup)));
        if (item == Item::Dns && IsDnsBackup(id)) results.push_back(KeepOrDrop(id, RestoreDns(id.substr(4), *backup)));
    }
    return Merge(results);
}

// 1.x surumleri yedek almiyordu. O surumu kullananlar icin Windows'un kendi degerleri.
Result ResetItem(Item item) {
    if (const RegistrySetting* s = FindSetting(item)) {
        // 1.x bu iki kaydi da yaziyordu, oyunlara etkisi yoktu.
        if (item == Item::Throttling && KeyExists("SOFTWARE\\MSMQ\\Parameters"))
            DeleteValue("SOFTWARE\\MSMQ\\Parameters", "TCPNoDelay");
        return KeepOrDrop(s->id, RestoreSetting(*s, s->hasDefault ? std::to_string(s->defaultValue) : "anahtar-yok"));
    }
    if (const ServiceSetting* s = FindService(item)) {
        if (!ReadItem(item).available)
            return Make(Outcome::Skipped, T("Bu bilgisayarda yok", "Not on this computer"));
        ServiceState wanted;
        wanted.startType = SERVICE_AUTO_START;
        wanted.delayed = s->defaultDelayed;
        wanted.running = true;
        return KeepOrDrop(std::string("svc.") + s->name, RestoreService(*s, EncodeService(wanted)));
    }
    std::vector<Result> results;
    for (const Adapter& adapter : ConnectedAdapters())
        results.push_back(KeepOrDrop("dns." + adapter.guid, RestoreDns(adapter.guid, "otomatik")));
    if (results.empty())
        return Make(Outcome::Skipped, T("Bağlı kablolu ya da Wi-Fi kartı yok", "No connected wired or Wi-Fi adapter"));
    return Merge(results);
}

size_t BackupCount() { return BackupNames().size(); }

PingResult Ping(int count, const std::function<void(int)>& progress) {
    PingResult result;
    HANDLE icmp = IcmpCreateFile();
    if (icmp == INVALID_HANDLE_VALUE) return result;
    char payload[32] = "qrux";
    std::vector<ULONGLONG> reply((sizeof(ICMP_ECHO_REPLY) + sizeof(payload) + 64) / sizeof(ULONGLONG) + 1);
    unsigned long total = 0;
    for (int i = 0; i < count; ++i) {
        if (progress) progress(i + 1);
        ++result.sent;
        const DWORD start = GetTickCount();
        const DWORD answers = IcmpSendEcho(icmp, 0x01010101 /* 1.1.1.1 */, payload, sizeof(payload), nullptr, reply.data(),
                                           static_cast<DWORD>(reply.size() * sizeof(ULONGLONG)), 2000);
        const auto* echo = reinterpret_cast<const ICMP_ECHO_REPLY*>(reply.data());
        if (answers > 0 && echo->Status == IP_SUCCESS) {
            result.fastest = result.received == 0 ? echo->RoundTripTime : std::min<unsigned long>(result.fastest, echo->RoundTripTime);
            result.slowest = std::max<unsigned long>(result.slowest, echo->RoundTripTime);
            total += echo->RoundTripTime;
            ++result.received;
        }
        const DWORD spent = GetTickCount() - start;
        if (i + 1 < count && spent < 400) Sleep(400 - spent);
    }
    IcmpCloseHandle(icmp);
    if (result.received) result.average = (total + result.received / 2) / result.received;
    return result;
}

std::string PingText(const PingResult& p) {
    if (p.received == 0) return T("Yanıt gelmedi", "No reply");
    std::string text = std::string(T("ortalama ", "average ")) + std::to_string(p.average) + " ms" +
                       T(", en düşük ", ", lowest ") + std::to_string(p.fastest) + T(", en yüksek ", ", highest ") +
                       std::to_string(p.slowest);
    const int lost = p.sent - p.received;
    if (lost) text += std::string(", ") + std::to_string(lost) + T(" kayıp", " lost");
    return text;
}
