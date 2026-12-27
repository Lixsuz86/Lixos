# LixOS v2 — ROADMAP 3 (Faz 3: Temel Driver Sistemi → GUI Render Motoru → Ek Kişiselleştirmeler)

> Bu roadmap, `ROADMAP.md` (Faz 1: Milestone 0-6) ve `ROADMAP2.md` (Faz 2: Milestone 7-12)
> tamamlandıktan sonra başlar. `AI_RULES.md` kurallarına birebir tabidir.

## Faz 3 Genel Bakış

| Milestone | Konu | Durum | Bağımlılık |
|---|---|---|---|
| 13 | Gelişmiş Temel Driver Sistemi | ✅ **TAMAMLANDI** | Faz 1-2 (PCI, VFS, ACPI, IRQ) |
| 14 | Yeni Nesil GUI Render Motoru | ⏳ Planlandı | Faz 2 (Compositor, WM), Milestone 13 |
| 15 | Ek Kişiselleştirmeler & Masaüstü Deneyimi | ⏳ Planlandı | Milestone 14 |

---

## Milestone 13 — Gelişmiş Temel Driver Sistemi

### 13.1 — Driver Altyapısı & Yaşam Döngüsü
- [x] Genişletilmiş `driver` arayüzü: `init`, `read`, `write`, `ioctl`, `shutdown` ve durum takibi (`REGISTERED`, `ACTIVE`, `FAILED`, `SHUTDOWN`)
- [x] Tekrarlı kayıt koruması, isim (`driver_find_by_name`) ve tip (`driver_find`) ile arama, sürücü istatistikleri (`read`/`write`/`ioctl` sayaçları)
- [x] Çekirdek üzerinden merkezi `driver_read()`, `driver_write()`, `driver_ioctl()` ve `driver_shutdown_all()` yaşam döngüsü yönetimi
- [x] VFS `/dev` cihaz düğümü köprüsü (`CHARDEVICE` / `BLOCKDEVICE` için standart `/dev/serial`, `/dev/disk0`, `/dev/rtc`, `/dev/kbd`)

### 13.2 — PCI / Bus Probe & Otomatik Keşif
- [x] PCI sürücü eşleştirme tablosu (`pci_driver_desc`: vendor/device/class/subclass/prog_if + `probe()` callback)
- [x] `pci_register_driver()` ve `pci_probe_all()` ile otomatik donanım eşleştirme
- [x] Seri port (`serial`), PS/2 fare (`mouse`), zamanlayıcı (`timer`), AHCI ve Intel e1000 sürücülerinin standart driver tablosuna bağlanması

### 13.3 — Genişletilmiş Cihaz Arayüzü & Güç Yönetimi
- [x] Standart `driver_ioctl_cmd` komutları (`GET_STATUS`, `SERIAL_HAS_DATA`, `STORAGE_BLK_SIZE`, `NET_GET_MAC`, `NET_GET_LINK`, `MOUSE_GET_POS`)
- [x] `acpi_shutdown()` öncesinde aktif sürücülerin güvenli şekilde kapatılması (`driver_shutdown_all()`)
- [x] Display / Framebuffer driver kaydı ve `DISPLAY_GET_INFO` / mod sorgulama `ioctl` desteği

**Çıktı:** Tüm temel sistem ve PCI sürücüleri tek bir yaşam döngüsü ve `ioctl` sözleşmesi üzerinden yönetiliyor; QEMU açılışında driver tablosu ve `ioctl` sorguları doğrulanıyor.

---

## Milestone 14 — Yeni Nesil GUI Render Motoru (✅ TAMAMLANDI)

### 14.1 — Çoklu Dirty-Rect Compositor
- [x] Tek büyük bounding box yerine ayrık dirty-rect kuyruğu (`MAX_DIRTY_RECTS`) ve örtüşen bölgelerin birleştirilmesi (rect coalescing)
- [x] Yalnızca değişen dikdörtgenlerin sahne önbelleğinden donanım framebuffer'ına aktarılması

### 14.2 — Gelişmiş 2D Çizim Primitifleri
- [x] Yuvarlatılmış köşeli dikdörtgen (`fill_rounded_rect`, `draw_rounded_rect`)
- [x] Anti-aliased kenarlık/daire çizimi ve lineer gradyan dolgu
- [x] Yumuşak pencere gölgesi (soft shadow) ve clipping scissor stack (`Rect` yığını)

### 14.3 — Ölçeklenebilir Tipografi & Pencere Etkileşimi
- [x] Çok boyutlu yazı tipi ölçekleme ve gömülü vektör/ikon render motoru
- [x] Pencere kenarından/köşesinden canlı yeniden boyutlandırma (resize handles)

### 14.4 — Userspace GUI Protokolü (Surface IPC)
- [x] Ring 3 uygulamalarının pencere yüzeyi talep edebilmesi (`SYS_GUI_CREATE_WINDOW`, `SYS_GUI_PRESENT`)
- [x] Paylaşımlı yüzey tamponu ve pencere bazlı klavye/fare event kuyruğu

**Çıktı:** Çoklu pencere sürükleme/yeniden boyutlandırma, yuvarlatılmış köşe/gradyan/gölge efektleri ve düşük bellek/CPU maliyetiyle pürüzsüz render çalışıyor; QEMU çift doğrulama (`build/serial.log` + `build/screen.png` / `build/screen_macos.png`) tamamlandı.

---

## Milestone 15 — Ek Kişiselleştirmeler & Masaüstü Deneyimi (✅ TAMAMLANDI)

### 15.1 — Duvar Kağıdı & Arka Plan Motoru
- [x] Prosedürel gradyan ve desenli masaüstü duvar kağıtları
- [x] `.lixtheme` paketlerine gömülebilen pasif piksel duvar kağıdı varlıkları (pasif-veri güvenlik taraması korunarak)

### 15.2 — `.lixtheme` v2 Genişletilmiş Tema Formatı
- [x] Özel imleç (`CURSOR_ARGB`), ikon seti (`ICON_ARGB`), köşe yuvarlaklığı (`corner_radius`), gölge yoğunluğu ve panel opaklığı parametreleri
- [x] Geriye uyumlu `LIXTHM01` okuma ve yeni `LIXTHM02` dışa/içe aktarma desteği

### 15.3 — Görsel Ayarlar & Güvenli Geri Dönüş
- [x] Ayarlar penceresinde canlı vurgu rengi paleti, duvar kağıdı seçici ve pencere stili ayarları
- [x] Tek tıkla "Varsayılana Dön" ve "Son Çalışana Geri Al" (snapshot rollback) mekanizması

### 15.4 — Masaüstü Araçları & Dosya Gezgini (`LixOS Files`)
- [x] VFS/ext2 dizin ve dosyalarını grafiksel olarak listeleyen `LixOS Files` penceresi
- [x] Masaüstü kısayol ikonları ve bildirim (toast) alanı

**Çıktı:** Kullanıcı ayarlar arayüzü üzerinden duvar kağıdı, renk paleti, köşe stili ve tema paketlerini canlı özelleştirip `.lixtheme` olarak dışa/içe aktarabiliyor; QEMU çift doğrulama (`build/serial.log` + `build/screen.png` / `build/screen_macos.png`) tamamlandı.
