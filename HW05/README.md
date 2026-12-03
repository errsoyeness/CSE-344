# HW05 – Öncelikli Kargo Dağıtım Simülasyonu

Sabit boyutlu bir **thread pool** üzerinde çalışan çok iş parçacıklı kargo dağıtım simülasyonu. Tüm siparişler başlangıçta bir öncelik kuyruğuna yüklenir, kurye thread'leri kuyruktan en öncelikli siparişi alıp teslim eder. Ctrl+C ile vardiya güvenli şekilde sonlandırılır: yoldaki teslimatlar tamamlanır, bekleyen siparişler iptal edilir.

## Kullanım
```sh
make
./cargoGTU -n 3 -i orders_example.txt -s stats.txt && cat stats.txt
```
- `-n`: kurye thread sayısı (≥ 1)
- `-i`: sipariş dosyası, her satır `id alıcı ÖNCELİK süre` (`EXPRESS`, `STANDARD`, `ECONOMY`, süre birimi 500 ms)
- `-s`: istatistik çıktı dosyası

Örnek girdi: [orders_example.txt](orders_example.txt)

## Modüller
| Dosya | Görev |
|-------|-------|
| `priority_queue.[ch]` | `(öncelik, id)` sıralı binary min-heap. Kendisi thread-safe değil, kilidi çağıran tutar |
| `shift.[ch]` | Paylaşılan durum (kuyruk, mutex, condvar, atomik sayaçlar, kurye listesi), siparişlerin yüklenmesi ve istatistik dosyası |
| `courier.[ch]` | Kurye thread fonksiyonu |
| `signals.[ch]` | SIGINT maskesi ve `sigwait` kullanan özel sinyal thread'i |
| `logger.[ch]` | `stdout`'a tek yol: `log_line()` çıktıları bir mutex ile sıralar |
| `main.c` | Argümanlar, thread'lerin oluşturulması ve join edilmesi, temizlik |

## Tasarım
- **Öncelik kuyruğu:** `EXPRESS=1 < STANDARD=2 < ECONOMY=3` olduğundan tek bir `(öncelik, id)` karşılaştırması hem öncelik sırasını hem aynı öncelikte küçük id'nin önce alınmasını garanti eder. Push ve pop O(log n), bu da kuyruk kilidinin kısa süre tutulmasını sağlar.
- **Senkronizasyon:**
  - Kuyruk: `queue_mutex` + `queue_cond`. Kurye boş kuyrukta `while` döngüsü içinde `pthread_cond_wait` ile bekler (spurious wakeup'a karşı). Busy waiting yoktur.
  - Toplam sayaçlar (`completed`, `cancelled`, `total_time`): C11 `_Atomic` ve `atomic_fetch_add` ile kilitsiz.
  - Kurye başına istatistikler: yalnızca sahibi olan thread yazar, ana thread `pthread_join` sonrası okur. Ek koruma gerekmez.
  - Log mutex'i kuyruk mutex'inden ayrıdır, iki kilit hiçbir zaman aynı anda tutulmaz.
- **Sinyal yönetimi (`sigwait`):** Signal handler hiç kullanılmaz. SIGINT tüm thread'lerde `pthread_sigmask` ile bloklanır ve özel bir sinyal thread'i `sigwait` ile bekler. Bu thread normal bağlamda çalıştığı için `printf`, mutex ve `pthread_cond_broadcast` güvenle kullanılabilir. SIGINT gelince bekleyen siparişleri `ORDER_CANCELLED` olarak boşaltır ve kuryeleri uyandırır. Başlamış bir teslimat asla yarıda kesilmez.
- **Doğal bitiş:** Vardiya normal bittiğinde ana thread `g_natural_shutdown` bayrağını set edip sinyal thread'ine `pthread_kill` ile SIGINT gönderir. Sinyal thread'i sessizce çıkar ve join edilir. Bayrağın sinyalden önce set edilmesi yarış durumunu engeller.
- **UTF-8 isimler:** Alıcı adı doğrulaması `isalnum` yerine "boşluk ve kontrol karakteri yok, en fazla 32 byte" kuralına göre yapılır. Böylece `Tarık_Demir` gibi Türkçe karakterli isimler kabul edilir.

## Test edilen senaryolar
Karışık öncelikli siparişlerde sıralamanın korunması, aynı öncelikte id sırası, çalışma sırasında SIGINT (yoldaki teslimatlar biter, kalanlar iptal edilir, `ps` ile thread kalmadığı kontrol edilir), Valgrind (0 hata, 0 sızıntı) ve 10 kurye ile art arda 5 çalıştırmada her siparişin tam bir kez teslim edilmesi. Testler Debian 12 üzerinde yapıldı.
