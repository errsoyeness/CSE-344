# HW04 – Eşzamanlı Log Analiz Pipeline'ı

Birden fazla log dosyasını aynı anda işleyen, **çok süreçli ve çok iş parçacıklı** bir analiz hattı. Log satırları okunur, seviyelerine göre dağıtılır, anahtar kelime ağırlıklı skorlar hesaplanır ve sonuçlar metin ve binary dosyalara yazılır. Tüm süreçler arası iletişim, `PTHREAD_PROCESS_SHARED` mutex ve condition variable'larla korunan paylaşımlı bellek bölgeleri üzerinden yapılır.

## Kullanım
```sh
make
./analyzer -c examples/basic.conf -f examples/filter.txt -k "error,fail,timeout" \
           -t 2 -w 2 -a 16 -b 16 -d 8 -o out.txt -O out.bin
```

| Bayrak | Anlamı |
|--------|--------|
| `-c` | Config dosyası: her satırda bir log dosyası yolu |
| `-f` | Öncelikli kaynak (SOURCE) listesi |
| `-k` | Virgülle ayrılmış anahtar kelimeler |
| `-t` / `-w` | Reader thread ve analyzer worker thread sayısı |
| `-a` / `-b` / `-d` | A, B ve D bölgelerinin tampon kapasiteleri |
| `-T` | Dispatcher zaman aşımı (varsayılan 10 sn) |
| `-o` / `-O` | Metin ve binary çıktı dosyaları |

Log satırı biçimi: `[zaman] [SEVİYE] [KAYNAK] mesaj`. Örnek girdiler [examples](examples) klasöründe.

## Mimari
| Bileşen | Görev |
|---------|-------|
| Ana süreç | Paylaşımlı belleği `mmap(MAP_SHARED\|MAP_ANONYMOUS)` ile kurar, çocukları fork'lar, watchdog thread'ini başlatır |
| Reader süreci (dosya başına) | Dosyayı byte aralıklarına bölüp T thread ile okur, bir parser thread'i girdileri A bölgesine yazar, pipe'a heartbeat gönderir |
| Dispatcher | A bölgesindeki girdileri seviyesine göre B[ERROR/WARN/INFO/DEBUG]'a, öncelikli kaynaktan gelenleri ayrıca D'ye yönlendirir |
| Analyzer (seviye başına, 4 adet) | W worker thread ile anahtar kelime skorlarını hesaplar, sonucu C bölgesine yazar |
| Aggregator | C'deki tüm sonuçları bekler, D'yi arka plan thread'inde boşaltır, çıktıları yazar |
| Watchdog thread | Heartbeat pipe'larını `select()` ile dinler, 3 saniyede bir ilerlemeyi `stderr`'e yazar |

## Öne çıkan tasarım kararları
- **Kilit sırası:** A → B → C → D sırası kesin uygulanır. Hiçbir kod yolu üst sıradaki bir kilidi tutarken alt sıradakini almaz ve kilit tutulurken I/O yapılmaz. Bu sayede deadlock oluşmaz.
- **Thread-local storage:** Her worker skorlarını `pthread_key_t` ile kendi TLS alanında kilitsiz biriktirir. Paylaşılan diziye aktarım TLS destructor'ında yapılır ve sonuçlar tüm `pthread_join`'lerden sonra okunur. İlk tasarımda aktarım barrier'da yapılıyordu, bu da yarış durumuna yol açıyordu.
- **Barrier ve raporlayan thread:** Worker'lar `pthread_barrier_wait()` ile buluşur, en düşük TID'e sahip thread (`syscall(SYS_gettid)`) sonuçları raporlar.
- **Çoklu EOF yönetimi:** Her reader seviye başına bir EOF işareti gönderir. Dispatcher, bir seviyede tüm reader'ların EOF'unu gördüğünde B'ye tek bir EOF iletir. `pthread_cond_timedwait` sayesinde çöken bir reader dispatcher'ı sonsuza kadar bekletmez.
- **Örtüşen anahtar kelime arama:** Kayan pencere ile her adımda bir karakter ilerlenir, böylece `errorerror` içinde `error` iki kez sayılır.
- **Atomik çıktı:** Dosyalar geçici bir dosyaya yazılıp `rename(2)` ile yerine konur. Binary dosya `0xC5E3440B` magic number'ı ile başlar.
- **SIGINT:** Handler içinde yalnızca async-signal-safe işlemler yapılır. Ctrl+C sonrası zombie süreç veya artık paylaşımlı bellek kalmaz.

## Test edilen senaryolar
Tek thread ile çok thread sonuçlarının aynı olması, yüksek eşzamanlılıkta (t=8, w=6) art arda çalıştırmalarda aynı toplam skor, boş filtre dosyası, Valgrind (0 hata, 0 sızıntı) ve Ctrl+C sonrası `ps`/`ipcs` kontrolü. Testler Debian 12 üzerinde yapıldı.
