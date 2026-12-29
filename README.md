# Qrux Network Optimizer

Windows'un birkaç ağ ve oyun ayarını değiştiren, sonra tek seçenekle eski hâline döndüren küçük bir konsol aracı. Bütün kod tek dosyada ([main.cpp](main.cpp)), çalıştırmadan önce ne yaptığını okuyabilirsin.

*A small Windows console tool that changes a few network and gaming settings and can put them back. English summary below.*

> Bu araç mucize vaat etmez. Ping'in çoğu internet hattına ve sunucunun uzaklığına bağlıdır, bir ayar bunu değiştiremez. Fark görüp görmediğini kendin ölç.

## Ne değiştirir

| Seçenek | Ayar | Yeni değer |
|---|---|---|
| **1. Ağ** | `NetworkThrottlingIndex`: ses ya da video çalarken Windows'un ağ trafiğine koyduğu sınır | sınırsız |
| | `NonBestEffortLimit`: öncelikli trafiğe ayrılabilen bant genişliği | 0 |
| | DNS: internete çıkan kablolu ve Wi-Fi kartlar | 1.1.1.1 ve 1.0.0.1 |
| | DNS önbelleği | temizlenir |
| **2. Sistem** | `SystemResponsiveness`: arka plan işlerine ayrılan işlemci payı | 10 |
| | `Tasks\Games\Priority`: oyun görevinin önceliği | 6 |
| | `DiagTrack` (telemetri) ve `WSearch` (arama dizini) servisleri | kapalı |

Menüde ayrıca ping testi ve şu anki değerleri gösteren bir seçenek var.

`WSearch` kapanınca Başlat menüsünde ve Dosya Gezgini'nde arama yavaşlar.

## Geri alma nasıl çalışır

- Bir ayar değişmeden önce eski değeri `HKLM\SOFTWARE\QruxNetworkOptimizer\Backup` altına yazılır. Yedek alınamazsa ayar değiştirilmez.
- **4. seçenek** her ayarı bu kayda döndürür: kayıt defteri değerleri, elle girdiğin DNS ve servislerin açılış türü.
- Aynı seçeneği iki kez çalıştırsan da ilk yedek korunur.
- Her adımdan sonra değer yeniden okunur. Geri alınamayan bir şey olursa `[HATA]` yazar ve yedeğini silmez.
- Temizlenen DNS önbelleği geri gelmez, Windows onu kendiliğinden yeniden doldurur.
- DNS'i değiştirilen ağ kartı bağlı değilse geri alma onu atlar. Bağlanıp yeniden çalıştır.

**1.x sürümünü kullandıysan:** o sürüm yedek almıyordu. Önce bir kez **5. seçenek** ile Windows varsayılanlarına dön. Bu seçenek elle girdiğin DNS'i de siler.

## Kurulum

1. [Releases](https://github.com/ozgurcagan/Qrux-Network-Optimizer/releases/latest) sayfasından `QruxNetworkOptimizer.exe` dosyasını indir. Bu sayfa 2.0.0 sürümünü anlatır, 1.2.2 ve öncesi yedek almaz.
2. Sağ tıkla, **Yönetici olarak çalıştır**'ı seç.

Dosya dijital olarak imzalı değil, bu yüzden SmartScreen uyarı verebilir. İndirdiğin dosyayı yanındaki `.sha256` ile karşılaştırabilir ya da kendin derleyebilirsin (MinGW-w64):

```bash
g++ main.cpp -o QruxNetworkOptimizer.exe -std=c++17 -O2 -s -static -liphlpapi
```

## Komut satırı

```text
QruxNetworkOptimizer.exe --network | --system | --undo | --defaults | --status
```

Hata olursa çıkış kodu 1 olur.

## Test

Her değişiklikte [GitHub Actions](.github/workflows/build.yml) programı derler ve bir Windows sunucusunda dener: ayarları uygular, geri alır ve bilgisayarın ilk hâline döndüğünü tek tek karşılaştırır. Test [tests/windows-test.ps1](tests/windows-test.ps1) içinde. Ping ya da FPS kazancı ölçülmüyor.

## English

Run as administrator and pick an option: network settings (throttling index, QoS reserve, Cloudflare DNS), system settings (game task priority, disables `DiagTrack` and `WSearch`), ping test, undo, Windows defaults, or show current values.

Every old value is saved under `HKLM\SOFTWARE\QruxNetworkOptimizer\Backup` before it changes, and undo restores exactly that, including manually set DNS servers. If a backup can't be written, the setting is left alone. Each step is read back and errors are reported.

This page describes version 2.0.0. If you used version 1.x, run option 5 once first, because that version kept no backup. It also clears manually set DNS.
