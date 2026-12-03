# HW02 – procSearch: Çok Süreçli Dosya Arama

Bir kök dizinde dosya adı desenine göre arama yapan, işi `fork()` ile oluşturulan 2–8 worker süreç arasında paylaştıran bir araç. Worker'lar sonuçları pipe ve sinyallerle ana sürece bildirir, ana süreç de sonuçları ağaç biçiminde ve bir özetle yazdırır.

## Kullanım
```sh
make
./procSearch -d <kök_dizin> -n <worker_sayısı> -f <desen> [-s <min_boyut>]
```
Örnek:
```sh
./procSearch -d /tmp/crawltest -n 3 -f 'rep+ort' -s 15
```

## Dosyalar
| Dosya | Görev |
|-------|-------|
| `main.c` | Argüman işleme, fork ve ana bekleme döngüsü |
| `signals.c` | Sinyal handler'ları ve SIGINT temizliği |
| `pattern.c` | Backtracking ile `+` destekli desen eşleştirici |
| `worker.c` | Özyinelemeli dizin gezme |
| `utils.c` | Pipe mesajı ayrıştırma, alt dizin toplama, int→string |
| `tree.c` | Birleştirilmiş ağaç çıktısı |

## Tasarım
- **İş bölme:** Kök dizinin alt dizinleri round-robin ile worker'lara dağıtılır. Alt dizin sayısı worker sayısından azsa worker sayısı düşürülür, hiç alt dizin yoksa ana süreç aramayı kendisi yapar.
- **Sinyaller (`sigaction`):**
  - `SIGUSR1`: worker işini bitirdi
  - `SIGCHLD`: `waitpid()` döngüsüyle çocuklar toplanır (zombie kalmaz), `SA_NOCLDSTOP` ile
  - `SIGINT`: bayrak set edilir, ana döngü worker'lara `SIGTERM` göndererek kısmi özetle çıkar
  - `SIGTERM`: worker bir sonraki adımda taramayı bırakır
- **Async-signal-safety:** Handler'larda yalnızca atomik bayrak/sayaç işlemleri, `waitpid()` ve `write()` kullanılır. Log mesajı `sprintf` yerine kendi `itos()` fonksiyonu ve `memcpy` ile oluşturulur.
- **Deadlock'suz bekleme:** Ana süreç busy-wait yerine `sigsuspend()` ile bekler. Döngü koşulu `SIGUSR1` sayısı yerine toplanan çocuk sayısıdır. Böylece `SIGUSR1` göndermeden ölen bir worker ana süreci sonsuza kadar bekletmez.
- **Pipe protokolü:** `boyut|yol|worker_idx` (eşleşme) ve `SCAN|sayı|worker_idx` (taranan dosya sayısı) mesajları. Okuma ucu `fcntl()` ile non-blocking yapılarak boşaltılır. Ayırıcı için `strrchr()` kullanıldığından adında `|` geçen dosyalar da doğru ayrıştırılır.
- **Desen eşleştirme:** Açgözlü (greedy) yaklaşım `er+ro+r` gibi desenlerde hata verdiği için backtracking yapan özyinelemeli eşleştirici yazıldı. Eşleşme büyük/küçük harf duyarsızdır ve dosya adının herhangi bir yerinde olabilir.

## Test senaryosu
```sh
mkdir -p /tmp/crawltest/alpha/sub1 /tmp/crawltest/beta /tmp/crawltest/gamma /tmp/crawltest/delta
echo 'quarterly report data' > /tmp/crawltest/alpha/report.txt
echo 'old duplicate report'  > /tmp/crawltest/alpha/sub1/repoort.txt
echo 'final version'         > /tmp/crawltest/beta/report_final.txt
echo 'archived report'       > /tmp/crawltest/gamma/repoooort.txt

./procSearch -d /tmp/crawltest -n 3 -f 'rep+ort'        # report.txt, report_final.txt
./procSearch -d /tmp/crawltest -n 3 -f 'rep+ort' -s 15  # sadece report.txt
./procSearch -d /tmp/crawltest -n 3 -f 'xyz+123'        # No matching files found
./procSearch -d /usr/share/doc -n 4 -f 'readme' 2>monitor.log   # Ctrl+C ile kesip zombie kontrolü
```
