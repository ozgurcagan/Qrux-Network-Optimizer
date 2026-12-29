#ifndef CORE_H
#define CORE_H

#include <functional>
#include <string>
#include <vector>

const char* const APP_VERSION = "2.1.0";

extern bool g_turkish;
const char* T(const char* turkish, const char* english);

enum class Item { Throttling, Qos, Dns, Responsiveness, GamePriority, Telemetry, Search };
enum class Outcome { Done, Skipped, Failed };

struct Result {
    Outcome outcome;
    std::string text;
};

struct ItemState {
    bool available = true;
    bool applied = false;    // su anki deger aracin yazacagi deger mi
    bool hasBackup = false;  // geri donulecek eski deger kayitli mi
    std::string value;
};

const std::vector<Item>& AllItems();
bool IsNetworkItem(Item item);
std::string ItemTitle(Item item);
std::string ItemDescription(Item item);

ItemState ReadItem(Item item);
Result ApplyItem(Item item);    // once yedek alir, sonra degistirir ve sonucu okur
Result RestoreItem(Item item);  // yedekteki degere doner
Result ResetItem(Item item);    // Windows varsayilanina doner
size_t BackupCount();
bool IsRunAsAdmin();

struct PingResult {
    int sent = 0;
    int received = 0;
    unsigned long average = 0, fastest = 0, slowest = 0;
};
PingResult Ping(int count, const std::function<void(int)>& progress = nullptr);
std::string PingText(const PingResult& result);

#endif
