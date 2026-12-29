# Qrux Network Optimizer

Windows'un birkaç ağ ve oyun ayarını değiştiren, sonra tek seçenekle eski hâline döndüren küçük bir Windows programı. Kurulum istemez. Ayarları değiştiren kodun tamamı [core.cpp](core.cpp) içinde, çalıştırmadan önce okuyabilirsin.

*A small Windows program that changes a few network and gaming settings and can put them back. English summary below.*

<img src="docs/pencere.png" width="480" alt="Program penceresi: ağ ve sistem ayarları, şu anki değerleri ve anahtarları">

> Bu araç mucize vaat etmez. Ping'in çoğu internet hattına ve sunucunun uzaklığına bağlıdır, bir ayar bunu değiştiremez. Fark görüp görmediğini kendin ölç.

## Ne değiştirir

| Bölüm | Ayar | Yeni değer |
|---|---|---|
| **Ağ** | `NetworkThrottlingIndex`: ses ya da video çalarken Windows'un ağ trafiğine koyduğu sınır | sınırsız |
| | `NonBestEffortLimit`: öncelikli trafiğe ayrılabilen bant genişliği | 0 |
| | DNS: internete çıkan kablolu ve Wi-Fi kartlar | 1.1.1.1 ve 1.0.0.1 |
| | DNS önbelleği | temizlenir |
| **Sistem** | `SystemResponsiveness`: arka plan işlerine ayrılan işlemci payı | 10 |
| | `Tasks\Games\Priority`: oyun görevinin önceliği | 6 |
| | `DiagTrack` (telemetri) ve `WSearch` (arama dizini) servisleri | kapalı |

Pencerede her ayarın şu anki değeri görünür. İstediğini aç, **Uygula**'ya bas. Ayrıca ping testi var. Türkçe ve İngilizce, açık ve koyu temada çalışır.

`WSearch` kapanınca Başlat menüsünde ve Dosya Gezgini'nde arama yavaşlar.

## Geri alma nasıl çalışır

- Bir ayar değişmeden önce eski değeri `HKLM\SOFTWARE\QruxNetworkOptimizer\Backup` altına yazılır. Yedek alınamazsa ayar değiştirilmez.
- **Eski hâline döndür** her ayarı bu kayda döndürür, tek bir ayarı kapatıp uygularsan yalnız o döner: kayıt defteri değerleri, elle girdiğin DNS ve servislerin açılış türü.
- Aynı ayarı iki kez uygulasan da ilk yedek korunur.
- Her adımdan sonra değer yeniden okunur. Geri alınamayan bir şey olursa satırı kırmızı olur ve yedeği silinmez.
- Temizlenen DNS önbelleği geri gelmez, Windows onu kendiliğinden yeniden doldurur.
- DNS'i değiştirilen ağ kartı bağlı değilse geri alma onu atlar. Bağlanıp yeniden çalıştır.

**1.x sürümünü kullandıysan:** o sürüm yedek almıyordu. Önce bir kez **Windows varsayılanları**'na bas. Bu seçenek elle girdiğin DNS'i de siler.

## Kurulum

1. [Releases](https://github.com/ozgurcagan/Qrux-Network-Optimizer/releases/latest) sayfasından `QruxNetworkOptimizer.exe` dosyasını indir. Bu sayfa 2.1.0 sürümünü anlatır, 1.2.2 ve öncesi yedek almaz.
2. Aç ve yönetici iznine **Evet** de. İzin vermezsen yalnız değerlere bakabilirsin.

Dosya dijital olarak imzalı değil, bu yüzden SmartScreen uyarı verebilir. İndirdiğin dosyayı yanındaki `.sha256` ile karşılaştırabilir ya da kendin derleyebilirsin (MinGW-w64):

```bat
build.cmd
```

## Komut satırı

```text
QruxNetworkOptimizer.exe --network | --system | --undo | --defaults | --status | --ping
```

Yönetici komut satırından çalıştır. Hata olursa çıkış kodu 1 olur.

## Test

Her değişiklikte [GitHub Actions](.github/workflows/build.yml) programı derler ve bir Windows sunucusunda dener. [Biri](tests/windows-test.ps1) komut satırından ayarları uygulayıp geri alır ve ilk hâliyle karşılaştırır, [öteki](tests/window-test.ps1) pencereyi açıp düğmelere basar.

**Henüz denenmedi:** Windows 10 ya da 11 yüklü gerçek bir ev bilgisayarında, yönetici izni ekranıyla ve Wi-Fi'da. Test sunucusu ping yanıtı almadığı için ping testinin sonucu da orada doğrulanamadı. Ping ya da FPS kazancı ölçülmedi. Bir sorun görürsen [Issues](https://github.com/ozgurcagan/Qrux-Network-Optimizer/issues) bölümüne yaz.

## English

Open it, allow administrator rights, switch on what you want and press Apply: network settings (throttling index, QoS reserve, Cloudflare DNS), system settings (game task priority, disables `DiagTrack` and `WSearch`), plus a ping test, undo and Windows defaults. The current value of every setting is shown.

Every old value is saved under `HKLM\SOFTWARE\QruxNetworkOptimizer\Backup` before it changes, and undo restores exactly that, including manually set DNS servers. If a backup can't be written, the setting is left alone. Each step is read back and errors are reported.

This page describes version 2.1.0. If you used version 1.x, press Windows defaults once first, because that version kept no backup. It also clears manually set DNS.

Each change is tested on a GitHub Windows server, from the command line and by clicking through the window. It has not been tested yet on a real Windows 10 or 11 home computer with the administrator prompt or on Wi-Fi.
