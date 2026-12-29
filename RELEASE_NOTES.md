## 2.0.0

**Geri alma artık gerçekten eski ayarlarına döner.**

- Her ayarın eski değeri değişmeden önce kaydedilir: kayıt defteri, elle girilmiş DNS ve servislerin durumu. Geri alma bu kayda döner.
- Aynı seçeneği iki kez çalıştırsan da ilk ayarların korunur.
- Her adımda sonuç okunup kontrol edilir. Olmayan bir şeye "başarılı" yazmaz.
- DNS yalnızca internete çıkan kablolu ve Wi-Fi kartlarda değişir. VPN kartlarına dokunmaz.
- İşe yaramayan ayarlar çıkarıldı: MSMQ `TCPNoDelay`, `GPU Priority` ve `SystemResponsiveness=0`.
- Winsock sıfırlaması çıkarıldı, çünkü geri alınamıyordu.
- Menüye "Windows varsayılanlarına dön" ve "şu anki değerler" eklendi. Komut satırından da çalışır.

**1.x kullandıysan:** o sürüm eski ayarlarını kaydetmiyordu. Bir kez 5. seçeneği çalıştır, sonra devam et. Bu seçenek elle girdiğin DNS'i de siler.
