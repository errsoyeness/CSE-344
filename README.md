# CSE-344 – System Programming (C, Linux)

Gebze Technical University, CSE-344 System Programming dersi kapsamında C dilinde, POSIX/Linux sistem çağrılarıyla yaptığım ödevler.

| Ödev | Konu | Öne çıkan konular |
|------|------|-------------------|
| [HW01](HW01) | `myFind`: kriterlere göre özyinelemeli dosya arama | `opendir`/`readdir`, `lstat`, `getopt`, kendi `+` regex eşleştiricisi, SIGINT |
| [HW02](HW02) | `procSearch`: çok süreçli (multi-process) dosya arama | `fork`, `pipe`, `sigaction`, `sigsuspend`, `waitpid`, async-signal-safety |
| [HW03](HW03) | Asansörlü bina simülasyonu: kelime taşıma ve eşzamanlı sıralama | POSIX shared memory, process-shared semaforlar, LOOK asansör algoritması |
| [HW04](HW04) | Çok süreçli ve çok iş parçacıklı log analiz pipeline'ı | `mmap` paylaşımlı bellek, process-shared mutex/condvar, TLS, barrier, `select` |
| [HW05](HW05) | Öncelikli kargo dağıtım simülasyonu (thread pool) | Thread pool, min-heap öncelik kuyruğu, C11 atomics, `sigwait` ile sinyal yönetimi |

Her klasörde kaynak kodlar, bir `Makefile` ve ödevi, tasarımı ve test senaryolarını anlatan bir README bulunur.

## Derleme

Linux (Debian 11/12 üzerinde test edildi) ve `gcc` gerekir.

```sh
cd HW02
make
make clean
```
