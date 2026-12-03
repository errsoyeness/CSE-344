# HW03 – Çok Süreçli Kelime Taşıma ve Eşzamanlı Sıralama Sistemi

Çok katlı bir bina simülasyonu. Girdi dosyasındaki her kelime harflerine ayrılır, harfler katlar arasında asansörlerle ayrı ayrı taşınır ve hedef katta sıralama süreçleri tarafından kelime yeniden oluşturulur. Tüm süreçler aynı anda çalışır ve tüm iletişim **POSIX shared memory** ile, senkronizasyon ise paylaşımlı bellekteki **POSIX semaforlarla** yapılır (pipe/socket/mesaj kuyruğu yok).

## Kullanım
```sh
make
./hw3 -f 4 -w 2 -l 2 -s 2 -c 5 -d 6 -r 6 -i input.txt -o output.txt
```

| Bayrak | Anlamı |
|--------|--------|
| `-f` | Kat sayısı |
| `-w` | Kat başına word-carrier süreç sayısı |
| `-l` | Kat başına letter-carrier süreç sayısı |
| `-s` | Kat başına sıralama süreci sayısı |
| `-c` | Bir katta aynı anda bulunabilecek en fazla kelime |
| `-d` | Teslimat asansörü kapasitesi |
| `-r` | Yeniden konumlandırma asansörü kapasitesi |
| `-i` / `-o` | Girdi ve çıktı dosyaları |

Girdi satırları `kelime_id kelime sıralama_katı` biçimindedir. Çıktı önce sıralama katına, sonra kelime id'sine göre sıralanır. Örnek [input.txt](input.txt) ve [output.txt](output.txt) klasörde var.

## Süreç türleri
| Süreç | Görev |
|-------|-------|
| Ana süreç (koordinatör) | Girdiyi okur, paylaşımlı belleği ve semaforları kurar, tüm çocukları oluşturur, bitişi izler, çıktıyı yazar |
| Word-carrier (kat başına) | Kelimeleri round-robin ile seçer ve "ya hep ya hiç" kabulü yapar: hem varış hem sıralama katında yer olmalı |
| Letter-carrier (hareketli) | Bulunduğu kattaki harf görevlerini alır, gerekirse teslimat asansörünü çağırıp harfi hedef kattaki sıralama alanına koyar |
| Sıralama süreci (kat başına) | Gelen harfleri doğru konumlara yerleştirip kelimeyi tamamlar |
| Teslimat asansörü | Harf taşıyan carrier'ları LOOK algoritmasıyla taşır |
| Yeniden konumlandırma asansörü | Boşta kalan carrier'ları rastgele bir kata taşır |

Bir katta hiç letter-carrier kalmazsa ana süreç o kata yenilerini oluşturur.

## Senkronizasyon
- Tüm durum, ana sürecin PID'si ile adlandırılan tek bir shared memory segmentinde tutulur (`/hw3_shm_<pid>`).
- `sem_init(pshared=1)` ile oluşturulan semaforlar: kelime seçimi (`rr_mtx`), kat kapasitesi kabulü (`adm_mtx`), kat başına görev alma (`task_mtx`), kelime başına sıralama kilidi (`sort_lock`), asansör kuyruğu (`elev.mtx`), istek bildirimi (`elev.avail`) ve carrier başına varış sinyali (`lc[i].done`).
- **Deadlock önleme:** mümkün olduğunca tek kilit tutulur, sabit kilit sırası uygulanır (`adm_mtx` → kat kilitleri), sıralama süreçlerinde `sem_trywait`, boşta beklemelerde zaman aşımlı bekleme kullanılır. Busy waiting yoktur.

## Sıralama algoritması
Her geçişte doğru yerdeki harf **sabitlenir** (`fix[i] = 1`). Yanlış yerdeki harf, hedefi boşsa oraya taşınır, sabitlenmemiş bir harfle doluysa yer değiştirilir. Sabitlenmiş konumlara bir daha dokunulmaz. `apple` gibi tekrar eden harfli kelimeler birkaç geçişte doğru sonuca yakınsar.

## Sonlandırma
Ana süreç tamamlanan kelime sayısını izler. Hepsi bitince (veya Ctrl+C gelince) `done` bayrağını set eder, bekleyen tüm semaforları uyandırır, çocuklara `SIGTERM` gönderir ve `waitpid` ile hepsini toplar. Ardından çıktı dosyasını ve istatistikleri (taşınan harf, asansör işlemleri, tekrar denemeler) yazdırır.
