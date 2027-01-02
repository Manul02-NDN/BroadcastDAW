# BroadcastDAW `v6.5.1` & ChronoFX Studio (`50/50 .cfx` + `ChronoFX.clap`)

[![Suite Release](https://img.shields.io/badge/LanVid_Suite-v6.5.1-0A84FF?style=flat-square&logo=github)](https://github.com/Manul02-NDN/lanvid/releases/latest)
[![ChronoOS Tandem](https://img.shields.io/badge/ChronoOS_Tandem-v2.4.1-2EA043?style=flat-square)](https://github.com/Manul02-NDN/ChronoOS/releases/latest)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue?style=flat-square)](LICENSE)

> **English Summary:** **BroadcastDAW v6.5.1** is a 100% sovereign open-source (`MIT`) 256-track live broadcast mixing console, non-linear audio editor (NLE), and multi-track `RF64 / BWF` recorder built directly on native OS APIs (Win32 + Direct2D + DirectWrite + `ISovereignAsio` / Split-Duplex WASAPI on Windows; Cocoa + CoreGraphics + CoreAudio HAL on macOS) with **zero JUCE, zero Qt, zero Steinberg VST/ASIO SDK, and zero RT heap allocations (`rt_alloc == 0`)**. Features 1-click **`CrossLink (256×256)`** live air integration (`+ Доріжки з ефіру CrossLink` for `8..256`-ch stage streams + Master Return Pair selector `1–2 .. 255–256`), the complete **50-plugin `ChronoFX (.cfx)`** DSP/instrument catalog, standalone **`ChronoFX_Rack`**, universal **`ChronoFX.clap` (CLAP v1.2)** bridge, and **`chrono_fabric_agent` (`CFAB2`)** distributed LAN audio fabric.

**BroadcastDAW `v6.5.1`** — багатоканальна ефірна цифрова аудіостанція (DAW), мікшерна консоль прямого ефіру, NLE-монтажна лінійка та хост відкритого формату плагінів **`ChronoFX (.cfx)`**, побудовані виключно на нативних системних API без сторонніх UI-фреймворків чи пропрієтарних SDK. Входить до складу єдиного пакета **[LanVid & CrossLink Studio Suite v6.5.1](https://github.com/Manul02-NDN/lanvid/releases/latest)**.

---

## Завантаження готових інсталяторів (`Suite v6.5.1`)

- **Windows x64 (`SSE4.2+` та `AVX2`):** **[`LanVid-Suite-Windows-x64-Setup.exe`](https://github.com/Manul02-NDN/lanvid/releases/latest/download/LanVid-Suite-Windows-x64-Setup.exe)** (`BroadcastDAW.exe`, `ChronoFX_Rack.exe`, `ChronoFX.clap` + `50/50 .cfx` у `Common Files\CLAP`, `chrono_fabric_agent.exe`, `broadcastdaw_cli.exe`)
- **macOS (`Apple Silicon arm64`):** **[`LanVid-Suite-macOS.pkg`](https://github.com/Manul02-NDN/lanvid/releases/latest/download/LanVid-Suite-macOS.pkg)** · **[`LanVid-Suite-macOS.dmg`](https://github.com/Manul02-NDN/lanvid/releases/latest/download/LanVid-Suite-macOS.dmg)**
- **Linux (`x86_64`):** **[`lanvid-suite_amd64.deb`](https://github.com/Manul02-NDN/lanvid/releases/latest/download/lanvid-suite_amd64.deb)** · **[`LanVid-Suite-Linux-x86_64.run`](https://github.com/Manul02-NDN/lanvid/releases/latest/download/LanVid-Suite-Linux-x86_64.run)**

---

## Основні можливості

1. **Нативний аудіорушій жорсткого реального часу (`rt_alloc == 0`):**
   - Власний чистий MIT COM-інтерфейс `ISovereignAsio` (STA-безпечна ініціалізація без заголовків Steinberg SDK), роздільний дуплексний режим **`Split-Duplex Audio I/O`** (незалежний вибір різних фізичних інтерфейсів для Входу й Виходу з автоматичним `Polyphase ASRC` узгодженням клоку), `WASAPI Shared / Exclusive` (`MMCSS Pro Audio`) та `CoreAudio HAL`.
   - Чесна цифрова маршрутизація без демо-генераторів: новий проєкт створюється чистим, остання робоча сесія автоматично відновлюється при запуску, повна підтримка кириличних `UTF-16` шляхів (`.bdshow`, системні діалоги Windows/macOS, `Drag & Drop` аудіофайлів).
2. **Повний каталог із `50 / 50` плагінів `ChronoFX v1.1 (.cfx)`, `ChronoFX_Rack` та `ChronoFX.clap`:**
   - 50 підписаних `Ed25519` капсул з інтерактивними графічними інтерфейсами: параметричні й динамічні еквалайзери (`ChronoQ-24`, `FeedbackShield-Live`, `Sculptor`), консольні преампи (`UnisonStrip`, `PassiveTube`, `APIVision`), шумоочищення мовлення (`VoicePure`, `RoomDry`, `StageGate`, `SplitEsser`, `HumMatrix`), компресори й автомікшер (`CompStress`, `CompOpto-2ADual`, `CompFET-76`, `VariMu-670`, `BroadcastRider-AGC`, `Automix64-DuganPro`), просторові алгоритми, мастеринг (`TruePeak-MaximizerIRC5`, `ITU-R BS.1770-4 LUFS`) та віртуальні інструменти (`ChronoDrums`, `ChronoSampler-ECC`, `ChronoKeys`, `PolyWave`).
   - Універсальний міст **`ChronoFX.clap`** відкриває всі 50 плагінів у REAPER, Bitwig Studio, Studio One та інших CLAP-хостах.
3. **Мережева інтеграція з `CrossLink`, `ChronoOS v2.4.1` та `OBS Studio` (3-кроковий Ефір до 256 каналів):**
   - Швидкий запуск ефіру в 1 клік: вибір `CrossLink (256×256)` у верхній панелі з вибором майстер-пари повернення (`CL 1–2 .. 255–256`) та кнопка **`+ Доріжки з ефіру CrossLink`**, яка автоматично створює `8..256` живих каналів із назвами стемів `CSPL2`, L/R панорамою та захищеним від кліпінгу балансом.
   - Прямий Zero-Copy міст спільної пам'яті `CrossLink SHM Ring v2` (`256×256` каналів `ULAC-256`).
   - Двопультовий сценічний тандем **`CSPL2 Stage Tandem`** (`HMAC-SHA256-64`) із сервером [`ChronoOS v2.4.1`](https://github.com/Manul02-NDN/ChronoOS): автоматична синхронізація 256 імен каналів, дистанційне керування преампами й безшовна цифрова компенсація гейну (`0.0000 dB`).
   - Демон **`chrono_fabric_agent` (`CFAB2`, `:50218/:50219`)**: публікація локальних звукових карт у спільну LAN-матрицю комплексу з `Silent-Skip` (`0` пакетів у тиші).
   - Автоматична синхронізація аудіо-під-відео **`BroadcastDAW_ChronoAV_v1`** із плагіном [`obs-lanvid`](https://github.com/Manul02-NDN/obs-lanvid).

---

## Збірка та верифікація (`SSE4.2` baseline + runtime `CPUID AVX2`)

```powershell
# Windows x64 (MSVC + Ninja)
cmake -S . -B build-win64 -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-win64 --config Release --parallel
ctest --test-dir build-win64 --output-on-failure
```

```bash
# macOS (arm64) / Linux (x86_64)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Скрипт ліцензійного та бінарного контролю `scripts/check_license_compliance.{ps1,sh}` у складі `ctest` автоматично перевіряє відсутність сторонніх залежностей у таблиці імпортів зібраних бінарників.

## Ліцензія
100% **[MIT License](LICENSE)**.
