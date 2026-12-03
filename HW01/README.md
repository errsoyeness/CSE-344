# HW01 – myFind: Özyinelemeli Dosya Arama

`find` komutunun sadeleştirilmiş bir versiyonu. Verilen dizinden başlayarak dizin ağacını özyinelemeli olarak gezer, verilen kriterlerin **hepsini** (AND mantığı) sağlayan dosyaları ağaç biçiminde yazdırır.

## Kullanım
```sh
make
./myFind -w <dizin> [-f <dosya_adı>] [-b <boyut>] [-t <tür>] [-p <izinler>] [-l <link_sayısı>]
```

| Bayrak | Anlamı |
|--------|--------|
| `-w` | Aranacak dizin (zorunlu) |
| `-f` | Dosya adı, `+` destekli ve büyük/küçük harf duyarsız (örn. `lost+file`) |
| `-b` | Dosya boyutu (byte) |
| `-t` | Dosya türü: `d`, `f`, `s`, `b`, `c`, `p`, `l` |
| `-p` | 9 karakterlik izin dizgesi (örn. `rwxr-xr--`) |
| `-l` | Hard link sayısı |

Örnek çıktı:
```
/home/user/dir
|--sub
|------lostttfile
```
Hiçbir dosya eşleşmezse `No file found` yazdırılır.

## Tasarım
- **Argüman işleme:** `getopt()` ile bayraklar tek bir `Criteria` yapısına okunur; verilmeyen kriterler sentinel değerlerle işaretlenir. Sayısal değerler `strtol()` ile doğrulanır, dizinin varlığı `stat()` ile kontrol edilir.
- **`+` regex eşleştirici:** Hiçbir regex kütüphanesi kullanmadan özyinelemeli `match_pattern()` fonksiyonu yazıldı. `c+` en az bir `c` ister, sonra fazlasını tüketip kalan desenle eşleşmeyi her konumda dener.
- **İki geçişli dizin gezme:** Ağaç çıktısında yalnızca sonuca giden dizinlerin görünmesi için önce `has_match()` alt ağaçta eşleşme olup olmadığını kontrol eder, ardından `search()` yazdırarak iner.
- **`lstat()`:** Sembolik linkler takip edilmez. Böylece döngüsel linklerde sonsuz döngü oluşmaz ve `-t l` doğru çalışır.
- **SIGINT:** `sigaction()` ile kurulan handler sadece `volatile sig_atomic_t` bir bayrağı set eder. Gezinti fonksiyonları bayrağı kontrol edip `closedir()` yaparak temiz şekilde çıkar.
- **Bellek:** Hiç dinamik bellek kullanılmaz, tüm tamponlar stack üzerindedir. Valgrind ile sızıntı yoktur.
- `-Wall -Wextra -ansi -pedantic` ile uyarısız derlenir. Tüm hata mesajları `stderr`'e yazılır.
