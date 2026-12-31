/*
 * Canonical Parameter & Default-State Catalog for all 50 ChronoFX (.cfx) Studio Capsules (#01..#50)
 * 100% matched to plugins_cfx param_values[0..N-1] indices and ranges.
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
 */
#ifndef DAW_CFX_PARAM_CATALOG_HPP
#define DAW_CFX_PARAM_CATALOG_HPP

#include "cfx/cfx_host.hpp"
#include <lanvid/fs_utf8.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace daw::cfx {

/* Matches daw::ui::CfxUnit values 1-to-1 */
enum class CatalogUnit : uint8_t {
    Plain = 0,
    Hz    = 1,
    dB    = 2,
    Ms    = 3,
    Pct   = 4,
    Ratio = 5,
    Semi  = 6,
    Ohm   = 7
};

struct CfxParamSpec {
    uint32_t    param_idx = 0u;
    const char *id        = "";
    const char *label_en  = "";
    const char *label_ua  = "";
    float       min_v     = 0.0f;
    float       max_v     = 1.0f;
    float       def_v     = 0.0f;
    CatalogUnit unit      = CatalogUnit::Plain;
};

struct CfxPluginCatalogInfo {
    const char               *category_ua = "Інше";
    uint8_t                   category_id = 0u; /* 1=EQ, 2=Analog, 3=Dyn, 4=RX/Vox, 5=Space, 6=Inst */
    std::vector<CfxParamSpec> params;
};

inline const std::unordered_map<std::string, CfxPluginCatalogInfo> &cfx_param_catalog_map() {
    using U = CatalogUnit;
    static const std::unordered_map<std::string, CfxPluginCatalogInfo> kMap = {
        /* 1. EQ & Spectrum */
        { "ChronoQ-24", { "EQ і Спектр", 1u, {
            { 10u, "k.b1f",   "Freq",      "Частота",   20.0f, 20000.0f, 2500.0f, U::Hz },
            { 11u, "k.b1g",   "Gain",      "Підсил.",  -18.0f,  18.0f,    0.0f, U::dB },
            { 12u, "k.b1q",   "Q / Slope", "Доброт.",    0.1f,  24.0f,    1.2f, U::Plain },
            { 2u,  "k.drive", "ADAA Warm", "Насич.",     0.0f,   1.0f,    0.0f, U::Pct },
            { 6u,  "k.spec",  "Spec Str",  "Спектр",     0.0f,   1.0f,    0.8f, U::Pct },
            { 0u,  "k.out",   "Output",    "Вихід",    -18.0f,  18.0f,    0.0f, U::dB }
        } } },
        { "FeedbackShield-Live", { "EQ і Спектр", 1u, {
            { 0u, "k.sens",  "Sens",      "Чутлив.",   0.0f,  1.0f,    0.8f, U::Pct },
            { 1u, "k.depth", "Max Depth", "Глибина", -48.0f,  0.0f,  -30.0f, U::dB },
            { 2u, "k.q",     "Notch Q",   "Доброт.",   5.0f, 80.0f,   45.0f, U::Plain },
            { 3u, "k.frz",   "Freeze",    "Замороз.",  0.0f,  1.0f,    0.0f, U::Plain }
        } } },
        { "PassiveTube-MasteringEQ", { "EQ і Спектр", 1u, {
            { 0u, "k.lf",   "Lo Freq",   "НЧ Част.",  20.0f,  100.0f,   60.0f, U::Hz },
            { 1u, "k.lb",   "Lo Boost",  "НЧ Підс.",   0.0f,   12.0f,    0.0f, U::dB },
            { 2u, "k.la",   "Lo Atten",  "НЧ Ослаб.",  0.0f,   12.0f,    0.0f, U::dB },
            { 3u, "k.hf",   "Hi Freq",   "ВЧ Част.", 3000.0f, 16000.0f, 8000.0f, U::Hz },
            { 4u, "k.hb",   "Hi Boost",  "ВЧ Підс.",   0.0f,   12.0f,    0.0f, U::dB },
            { 5u, "k.hbw",  "Hi BW",     "ВЧ Шир.",    0.2f,    3.0f,    1.0f, U::Plain }
        } } },
        { "Sculptor-ResonanceGuard", { "EQ і Спектр", 1u, {
            { 0u, "k.dep",  "Res Depth", "Глибина",    0.0f,   1.0f,    0.8f, U::Pct },
            { 1u, "k.tilt", "Tilt",      "Нахил",    -12.0f,  12.0f,    0.0f, U::dB }
        } } },
        { "AutoMatch-TonalRadarEQ", { "EQ і Спектр", 1u, {
            { 0u, "k.lref", "Learn Ref", "Вчити Ет.",  0.0f,   1.0f,    0.0f, U::Plain },
            { 1u, "k.lsrc", "Learn Src", "Вчити Дж.",  0.0f,   1.0f,    0.0f, U::Plain },
            { 2u, "k.amt",  "Amount",    "Сила",       0.0f,   1.0f,    0.5f, U::Pct }
        } } },
        { "MasterOzone-StabilizerSuite", { "EQ і Спектр", 1u, {
            { 0u, "k.stab", "Stabilize", "Стабіліз.",  0.0f,   1.0f,    0.75f, U::Pct },
            { 1u, "k.cut",  "Cut Only",  "Лише зріз",  0.0f,   1.0f,    0.0f,  U::Plain },
            { 3u, "k.exc",  "Exciter",   "Ексайтер",   0.0f,   1.0f,    0.20f, U::Pct },
            { 4u, "k.mhz",  "Mono Hz",   "Моно НЧ",   40.0f, 300.0f,  120.0f,  U::Hz },
            { 5u, "k.men",  "Mono On",   "Моно Ув.",   0.0f,   1.0f,    1.0f,  U::Plain },
            { 6u, "k.ceil", "Ceiling",   "Стеля",      0.1f,   1.0f,    0.98f, U::Pct }
        } } },
        { "HumMatrix-5060", { "EQ і Спектр", 1u, {
            { 0u, "k.base", "Mains Hz",  "Мережа Гц", 50.0f,  60.0f,   50.0f, U::Hz },
            { 1u, "k.auto", "Auto Trk",  "Автотрек",   0.0f,   1.0f,    1.0f, U::Plain },
            { 2u, "k.nh",   "Harmonics", "Гармоніки",  1.0f,  16.0f,   10.0f, U::Plain },
            { 3u, "k.q",    "Notch Q",   "Доброт.",   10.0f,  80.0f,   35.0f, U::Plain },
            { 4u, "k.odd",  "Odd On",    "Непарні",    0.0f,   1.0f,    1.0f, U::Plain },
            { 5u, "k.even", "Even On",   "Парні",      0.0f,   1.0f,    1.0f, U::Plain }
        } } },

        /* 2. Analog & Saturation */
        { "UnisonStrip-British73-SSL", { "Аналог і Сатурація", 2u, {
            { 0u, "k.pre",  "Preamp",    "Преамп",   -12.0f,  24.0f,    0.0f, U::dB },
            { 1u, "k.drv",  "Drive",     "Драйв",      0.0f,   1.0f,    0.25f, U::Pct },
            { 4u, "k.lo",   "Low EQ",    "НЧ EQ",    -15.0f,  15.0f,    0.0f, U::dB },
            { 5u, "k.mid",  "Mid EQ",    "СЧ EQ",    -15.0f,  15.0f,    0.0f, U::dB },
            { 6u, "k.hi",   "High EQ",   "ВЧ EQ",    -15.0f,  15.0f,    0.0f, U::dB },
            { 7u, "k.gate", "Gate Thr",  "Поріг Гейт",-80.0f,  0.0f,  -80.0f, U::dB }
        } } },
        { "APIVision-PunchStrip", { "Аналог і Сатурація", 2u, {
            { 0u, "k.pre",  "Preamp",    "Преамп",   -12.0f,  24.0f,    0.0f, U::dB },
            { 1u, "k.drv",  "2520 Drv",  "Драйв",      0.0f,   1.0f,    0.25f, U::Pct },
            { 6u, "k.thr",  "Comp Thr",  "Поріг",    -40.0f,   0.0f,  -12.0f, U::dB },
            { 7u, "k.rat",  "Ratio",     "Співв.",     1.0f,  20.0f,    4.0f, U::Ratio },
            { 8u, "k.fb",   "Old FB",    "Реж. FB",    0.0f,   1.0f,    0.0f, U::Plain },
            { 9u, "k.thr2", "Thrust",    "Thrust",     0.0f,   1.0f,    1.0f, U::Plain }
        } } },
        { "TapeMaster-OxideStuder", { "Аналог і Сатурація", 2u, {
            { 0u, "k.ips",  "Speed IPS", "Швидкість",  0.0f,   2.0f,    1.0f, U::Plain },
            { 1u, "k.form", "Formula",   "Плівка",     0.0f,   3.0f,    1.0f, U::Plain },
            { 2u, "k.drv",  "Drive",     "Драйв",    -12.0f,  18.0f,    3.0f, U::dB },
            { 3u, "k.bias", "Bias",      "Підмагн.",   0.0f,   1.0f,    0.5f, U::Pct },
            { 5u, "k.bump", "Head Bump", "НЧ Підйом",  0.0f,   1.0f,    1.0f, U::Pct },
            { 6u, "k.out",  "Output",    "Вихід",    -18.0f,  12.0f,    0.0f, U::dB }
        } } },
        { "Decapitate5-CultureTube", { "Аналог і Сатурація", 2u, {
            { 0u, "k.sty",  "Style",     "Стиль",      0.0f,   4.0f,    3.0f, U::Plain },
            { 1u, "k.drv",  "Drive",     "Драйв",      0.0f,   1.0f,    0.45f, U::Pct },
            { 2u, "k.pun",  "Punish",    "Punish",     0.0f,   1.0f,    0.0f, U::Plain },
            { 3u, "k.thmp", "Thump Hz",  "НЧ Гц",     20.0f, 120.0f,   30.0f, U::Hz },
            { 4u, "k.tone", "Tone",      "Тон",       -1.0f,   1.0f,    0.0f, U::Plain },
            { 6u, "k.mix",  "Mix",       "Мікс",       0.0f,   1.0f,    1.0f, U::Pct }
        } } },
        { "SubHarmonic-BassForge", { "Аналог і Сатурація", 2u, {
            { 0u, "k.sub1", "Sub -1Oct", "Саб -1",     0.0f,   1.0f,    0.70f, U::Pct },
            { 1u, "k.sub2", "Sub -2Oct", "Саб -2",     0.0f,   1.0f,    0.20f, U::Pct },
            { 2u, "k.det",  "Detect Hz", "Детект Гц", 40.0f, 180.0f,   90.0f, U::Hz },
            { 3u, "k.pnch", "Punch",     "Удар",       0.0f,   1.0f,    0.50f, U::Pct },
            { 4u, "k.grd",  "Guard Hz",  "Фільтр НЧ", 16.0f,  45.0f,   24.0f, U::Hz },
            { 5u, "k.drv",  "Drive",     "Драйв",      0.0f,   1.0f,    0.15f, U::Pct }
        } } },

        /* 3. Dynamics & Mastering */
        { "StageGate-DeBleed", { "Динаміка і Мастер", 3u, {
            { 0u, "k.thr",  "Threshold", "Поріг",    -80.0f,   0.0f,  -48.0f, U::dB },
            { 1u, "k.rng",  "Range",     "Діапазон", -80.0f,   0.0f,  -24.0f, U::dB },
            { 2u, "k.deb",  "De-Bleed",  "Ізоляція",   0.0f,   1.0f,    0.85f, U::Pct },
            { 3u, "k.hld",  "Hold",      "Утрим.",     5.0f, 500.0f,   60.0f, U::Ms }
        } } },
        { "SplitEsser-BreathControl", { "Динаміка і Мастер", 3u, {
            { 0u, "k.sz",   "S/Z Freq",  "Част. С/З",4000.0f, 12000.0f, 7000.0f, U::Hz },
            { 1u, "k.sh",   "Sh Freq",   "Част. Ш",  2000.0f,  6000.0f, 3500.0f, U::Hz },
            { 2u, "k.sens", "Sens",      "Чутлив.",    0.0f,    1.0f,    0.7f,  U::Pct },
            { 3u, "k.gr",   "Max GR",    "Макс. GR", -24.0f,    0.0f,  -15.0f,  U::dB },
            { 4u, "k.brth", "Breath dB", "Дихання",  -36.0f,    0.0f,  -18.0f,  U::dB },
            { 5u, "k.ben",  "Breath On", "Дих. Ув.",   0.0f,    1.0f,    1.0f,  U::Plain }
        } } },
        { "CompStress-VCAPro", { "Динаміка і Мастер", 3u, {
            { 0u, "k.thr",  "Threshold", "Поріг",    -60.0f,   0.0f,  -16.0f, U::dB },
            { 1u, "k.rat",  "Ratio",     "Співв.",     1.0f,  20.0f,    4.0f, U::Ratio },
            { 2u, "k.att",  "Attack",    "Атака",      0.1f, 100.0f,    5.0f, U::Ms },
            { 3u, "k.rel",  "Release",   "Реліз",     10.0f, 1000.0f, 100.0f, U::Ms },
            { 6u, "k.dist", "Dist Amt",  "Насич.",     0.0f,   1.0f,    0.4f, U::Pct },
            { 7u, "k.out",  "Makeup",    "Вихід",    -12.0f,  24.0f,    0.0f, U::dB }
        } } },
        { "CompOpto-2ADual", { "Динаміка і Мастер", 3u, {
            { 0u, "k.pr",   "Peak Red",  "Компресія",  0.0f,   1.0f,    0.5f, U::Pct },
            { 1u, "k.gain", "Gain",      "Підсил.",  -12.0f,  24.0f,    0.0f, U::dB },
            { 2u, "k.lim",  "Limit",     "Лімітер",    0.0f,   1.0f,    0.0f, U::Plain },
            { 3u, "k.t4b",  "Gray T4B",  "T4B Реж.",   0.0f,   1.0f,    0.0f, U::Plain },
            { 4u, "k.hf",   "HF Emph",   "ВЧ Акц.",    0.0f,   1.0f,    0.3f, U::Pct }
        } } },
        { "CompFET-76RevSuite", { "Динаміка і Мастер", 3u, {
            { 0u, "k.in",   "Input",     "Вхід",     -12.0f,  24.0f,    0.0f, U::dB },
            { 1u, "k.out",  "Output",    "Вихід",    -18.0f,  18.0f,    0.0f, U::dB },
            { 2u, "k.att",  "Attack",    "Атака",     20.0f, 800.0f,  100.0f, U::Ms },
            { 3u, "k.rel",  "Release",   "Реліз",     50.0f, 1100.0f, 150.0f, U::Ms },
            { 4u, "k.rat",  "Ratio",     "Співв.",     0.0f,   4.0f,    0.0f, U::Plain },
            { 6u, "k.mix",  "Mix",       "Мікс",       0.0f,   1.0f,    1.0f, U::Pct }
        } } },
        { "VariMu-TubeMaster670", { "Динаміка і Мастер", 3u, {
            { 0u, "k.thr",  "AC Thresh", "Поріг AC",   0.0f,   1.0f,    0.5f, U::Pct },
            { 1u, "k.bias", "DC Bias",   "Зміщ. DC",   0.0f,   1.0f,    0.4f, U::Pct },
            { 2u, "k.tc",   "Time Cst",  "Швидк.",     0.0f,   5.0f,    1.0f, U::Plain },
            { 4u, "k.lnk",  "Ch Link",   "Зв'язок",    0.0f,   1.0f,    1.0f, U::Pct },
            { 7u, "k.out",  "Makeup",    "Вихід",    -12.0f,  18.0f,    0.0f, U::dB }
        } } },
        { "Multiband-OTTImpact6", { "Динаміка і Мастер", 3u, {
            { 0u, "k.dep",  "OTT Depth", "Глибина",    0.0f,   1.0f,    0.7f, U::Pct },
            { 1u, "k.up",   "Up Thr",    "Поріг Вг.",-48.0f,  -6.0f,  -24.0f, U::dB },
            { 2u, "k.dn",   "Down Thr",  "Поріг Вн.",-36.0f,   0.0f,  -10.0f, U::dB },
            { 3u, "k.flr",  "Floor",     "Підлога",  -90.0f, -40.0f,  -75.0f, U::dB },
            { 4u, "k.imp",  "Impact",    "Імпакт",     0.0f,   1.0f,    0.0f, U::Pct }
        } } },
        { "BroadcastRider-AGC", { "Динаміка і Мастер", 3u, {
            { 0u, "k.tgt",  "Target",    "Ціль",     -36.0f,  -6.0f,  -18.0f, U::dB },
            { 1u, "k.rng",  "Range",     "Діапазон",   0.0f,  24.0f,   12.0f, U::dB },
            { 2u, "k.frz",  "Freeze",    "Поріг тиші",-70.0f,-20.0f,  -48.0f, U::dB },
            { 3u, "k.spd",  "Speed",     "Швидкість",  0.05f,  1.0f,    0.35f, U::Pct }
        } } },
        { "Automix64-DuganPro", { "Динаміка і Мастер", 3u, {
            { 0u, "k.grp",  "Group",     "Група",      0.0f,   3.0f,    0.0f, U::Plain },
            { 1u, "k.wgt",  "Weight",    "Вага",       0.1f,   4.0f,    1.0f, U::Plain },
            { 2u, "k.chr",  "Chairman",  "Головний",   0.0f,   1.0f,    0.0f, U::Plain }
        } } },
        { "Transient-LowEndFocus", { "Динаміка і Мастер", 3u, {
            { 0u, "k.spl",  "Split Hz",  "Розділ Гц", 60.0f, 500.0f,  180.0f, U::Hz },
            { 1u, "k.cnt",  "Contrast",  "Контраст",  -1.0f,   1.0f,    0.7f, U::Plain },
            { 2u, "k.mm",   "Mono Low",  "Моно НЧ",    0.0f,   1.0f,    1.0f, U::Pct },
            { 3u, "k.hat",  "Hi Attack", "ВЧ Атака",  -1.0f,   1.0f,    0.0f, U::Plain }
        } } },
        { "TruePeak-MaximizerIRC5", { "Динаміка і Мастер", 3u, {
            { 0u, "k.drv",  "Drive",     "Драйв",      0.0f,  18.0f,    0.0f, U::dB },
            { 1u, "k.ceil", "Ceiling",   "Стеля",    -12.0f,  -0.1f,   -1.0f, U::dB },
            { 2u, "k.irc",  "IRC Mode",  "Режим IRC",  0.0f,   4.0f,    3.0f, U::Plain },
            { 3u, "k.dth",  "Dither",    "Дитеринг",   0.0f,   2.0f,    0.0f, U::Plain }
        } } },
        { "R128-CodecTonalAudit", { "Динаміка і Мастер", 3u, {
            { 0u, "k.mode", "Audit",     "Режим",      0.0f,   4.0f,    0.0f, U::Plain },
            { 1u, "k.cod",  "Codec",     "Кодек",      0.0f,   3.0f,    1.0f, U::Plain }
        } } },
        { "AutoAlign-MicPhase", { "Динаміка і Мастер", 3u, {
            { 0u, "k.cal",  "Calibrate", "Калібр.",    0.0f,   1.0f,    0.0f, U::Plain },
            { 1u, "k.rot",  "Phase Deg", "Фаза °",     0.0f, 360.0f,    0.0f, U::Plain },
            { 2u, "k.byp",  "Bypass Al", "Обхід",      0.0f,   1.0f,    0.0f, U::Plain }
        } } },

        /* 4. RX Restoration & Vocals */
        { "VoicePure-RXLive", { "Чистка і Вокал", 4u, {
            { 0u, "k.dn",   "Denoise",   "Шумодав",    0.0f,   1.0f,    0.65f, U::Pct },
            { 1u, "k.hf",   "HF Recov",  "ВЧ Відн.",   0.0f,   1.0f,    0.50f, U::Pct },
            { 2u, "k.lrn",  "Learn",     "Вчити шум",  0.0f,   1.0f,    0.0f,  U::Plain }
        } } },
        { "RoomDry-DeReverb", { "Чистка і Вокал", 4u, {
            { 0u, "k.amt",  "De-Reverb", "Сухість",    0.0f,   1.0f,    0.65f, U::Pct },
            { 1u, "k.rt",   "Room RT60", "Хвіст с",    0.2f,   3.0f,    0.8f,  U::Plain }
        } } },
        { "Plosive-RustleGuard", { "Чистка і Вокал", 4u, {
            { 0u, "k.pl",   "Plosive",   "Плозиви",    0.0f,   1.0f,    0.80f, U::Pct },
            { 1u, "k.rs",   "Rustle",    "Шелест",     0.0f,   1.0f,    0.50f, U::Pct }
        } } },
        { "DeClip-DeClickRescue", { "Чистка і Вокал", 4u, {
            { 0u, "k.thr",  "Clip Thr",  "Поріг Кліп",-24.0f,  0.0f,   -6.5f, U::dB },
            { 1u, "k.dc",   "De-Clip",   "Де-кліп",    0.0f,   1.0f,    1.0f, U::Plain },
            { 2u, "k.dk",   "De-Click",  "Де-клік",    0.0f,   1.0f,    1.0f, U::Plain },
            { 3u, "k.out",  "Out Trim",  "Вихід",    -12.0f,   0.0f,   -1.0f, U::dB }
        } } },
        { "VocalMantra-StageMix", { "Чистка і Вокал", 4u, {
            { 0u, "k.gate", "Gate Thr",  "Гейт",     -80.0f,   0.0f,  -60.0f, U::dB },
            { 1u, "k.sclp", "Sculpt",    "Скульпт",    0.0f,   1.0f,    0.35f, U::Pct },
            { 2u, "k.air",  "Air dB",    "Повітря",   -6.0f,  12.0f,    2.0f, U::dB },
            { 3u, "k.cmp",  "Comp",      "Компрес.",   0.0f,   1.0f,    0.45f, U::Pct },
            { 5u, "k.sat",  "Sat Drive", "Сатурац.",   0.0f,   1.0f,    0.25f, U::Pct },
            { 7u, "k.dbl",  "Doubler",   "Даблер",     0.0f,   1.0f,    0.20f, U::Pct }
        } } },
        { "PitchLive-ZeroTune", { "Чистка і Вокал", 4u, {
            { 0u, "k.scl",  "Scale",     "Лад",        0.0f,   4.0f,    0.0f, U::Plain },
            { 1u, "k.root", "Root",      "Тоніка",     0.0f,  11.0f,    0.0f, U::Plain },
            { 2u, "k.spd",  "Retune",    "Швидк.",     0.0f, 100.0f,   10.0f, U::Ms },
            { 3u, "k.hum",  "Humanize",  "Живість",    0.0f,   1.0f,    0.2f, U::Pct },
            { 4u, "k.amt",  "Amount",    "Сила",       0.0f,   1.0f,    1.0f, U::Pct },
            { 5u, "k.fmt",  "Formant",   "Формант",    0.0f,   1.0f,    1.0f, U::Plain }
        } } },
        { "Harmony-MicroShift8", { "Чистка і Вокал", 4u, {
            { 0u, "k.msk",  "Voices",    "Голоси",     1.0f, 255.0f,   48.0f, U::Plain },
            { 1u, "k.hmix", "Harm Mix",  "Гармонія",   0.0f,   1.0f,    0.55f, U::Pct },
            { 2u, "k.msh",  "MicroShft", "Мікрозсув",  0.0f,   1.0f,    0.35f, U::Pct },
            { 3u, "k.hum",  "Humanize",  "Живість",    0.0f,   1.0f,    0.30f, U::Pct },
            { 4u, "k.min",  "Minor",     "Мінор",      0.0f,   1.0f,    0.0f, U::Plain }
        } } },
        { "AlterFormant-Throat", { "Чистка і Вокал", 4u, {
            { 0u, "k.pit",  "Pitch st",  "Тон пт.",  -12.0f,  12.0f,    0.0f, U::Plain },
            { 1u, "k.fmt",  "Formant",   "Формант",  -12.0f,  12.0f,    0.0f, U::Plain },
            { 2u, "k.lnk",  "Link",      "Зв'язок",    0.0f,   1.0f,    0.0f, U::Plain },
            { 3u, "k.mod",  "Mode",      "Режим",      0.0f,   2.0f,    0.0f, U::Plain },
            { 4u, "k.drv",  "Drive",     "Драйв",      0.0f,   1.0f,    0.15f, U::Pct },
            { 5u, "k.mix",  "Mix",       "Мікс",       0.0f,   1.0f,    1.0f, U::Pct }
        } } },
        { "MatrixVocoder-TalkBox32", { "Чистка і Вокал", 4u, {
            { 0u, "k.fsh",  "Formant",   "Зсув Форм.",-12.0f, 12.0f,    0.0f, U::Plain },
            { 1u, "k.rel",  "Release",   "Реліз",     0.005f,  0.5f,   0.02f, U::Plain },
            { 2u, "k.sib",  "Sibilance", "Сибілянти",  0.0f,   1.0f,    0.15f, U::Pct },
            { 3u, "k.frz",  "Freeze",    "Замороз.",   0.0f,   1.0f,    0.0f, U::Plain },
            { 5u, "k.mix",  "Mix",       "Мікс",       0.0f,   1.0f,    1.0f, U::Pct },
            { 6u, "k.gn",   "Gain",      "Підсил.",    0.5f,   6.0f,    3.0f, U::Plain }
        } } },
        { "AmpForge-StageRigCapture", { "Гітара і Модуляція", 4u, {
            { 0u, "k.ch",   "Amp Ch",    "Канал",      0.0f,   3.0f,    2.0f, U::Plain },
            { 1u, "k.gn",   "Gain",      "Гейн",       0.0f,   1.0f,    0.65f, U::Pct },
            { 2u, "k.od",   "Overdrive", "Овердрайв",  0.0f,   1.0f,    0.30f, U::Pct },
            { 3u, "k.cab",  "Cab Blend", "Кабінет",    0.0f,   1.0f,    0.50f, U::Pct },
            { 8u, "k.out",  "Out Lvl",   "Вихід",      0.0f,   2.0f,    0.85f, U::Pct },
            { 4u, "k.cbyp", "Cab Byp",   "Без Каб.",   0.0f,   1.0f,    0.0f, U::Plain }
        } } },
        { "Dimension-Chorus2290", { "Гітара і Модуляція", 4u, {
            { 0u, "k.top",  "Topology",  "Модель",     0.0f,   2.0f,    0.0f, U::Plain },
            { 1u, "k.mod",  "Dim Mode",  "Режим",      0.0f,   3.0f,    3.0f, U::Plain },
            { 2u, "k.rt",   "Rate Hz",   "Швидк. Гц",  0.05f,  5.0f,    0.55f, U::Hz },
            { 3u, "k.dep",  "Depth",     "Глибина",    0.0f,   1.0f,    0.65f, U::Pct },
            { 4u, "k.dck",  "Ducking",   "Дакінг",     0.0f,   1.0f,    0.40f, U::Pct },
            { 5u, "k.mix",  "Mix",       "Мікс",       0.0f,   1.0f,    0.60f, U::Pct }
        } } },
        { "RhythmMod-Rack", { "Гітара і Модуляція", 4u, {
            { 0u, "k.mod",  "Mode",      "Режим",      0.0f,   5.0f,    3.0f, U::Plain },
            { 1u, "k.dep",  "Depth",     "Глибина",    0.0f,   1.0f,    0.80f, U::Pct },
            { 2u, "k.sub",  "Subdiv",    "Ритм",       0.0f,   5.0f,    2.0f, U::Plain },
            { 3u, "k.fb",   "Res/FB",    "Резонанс",   0.0f,   0.95f,   0.45f, U::Pct },
            { 4u, "k.les",  "Leslie",    "Леслі",      0.0f,   1.0f,    0.0f, U::Plain },
            { 5u, "k.mix",  "Mix",       "Мікс",       0.0f,   1.0f,    1.0f, U::Pct }
        } } },

        /* 5. Space, Delays & Stereo 3D */
        { "VintageSpace-70s80sNow", { "Простір і Ділей", 5u, {
            { 0u, "k.era",  "Era",       "Епоха",      0.0f,   2.0f,    2.0f, U::Plain },
            { 1u, "k.dec",  "Decay s",   "Хвіст с",    0.2f,  12.0f,    2.2f, U::Plain },
            { 2u, "k.pre",  "Pre-Delay", "Затримка",   0.0f, 150.0f,   15.0f, U::Ms },
            { 3u, "k.dmp",  "Damp Hz",   "Демпф. Гц",1000.0f, 18000.0f, 8000.0f, U::Hz },
            { 4u, "k.dck",  "Ducker",    "Дакер",      0.0f,   1.0f,    0.0f, U::Pct },
            { 5u, "k.mix",  "Mix",       "Мікс",       0.0f,   1.0f,    0.35f, U::Pct }
        } } },
        { "CapitolChambers-TrueRoom", { "Простір і Ділей", 5u, {
            { 0u, "k.chm",  "Chamber",   "Камера",     0.0f,   3.0f,    0.0f, U::Plain },
            { 1u, "k.dst",  "Mic Dist",  "Дистанція",  0.05f,  0.95f,   0.5f, U::Pct },
            { 2u, "k.wll",  "Wall Mat",  "Стіни",      0.0f,   3.0f,    0.0f, U::Plain },
            { 4u, "k.dec",  "Decay s",   "Хвіст с",    0.3f,   6.0f,    1.8f, U::Plain },
            { 5u, "k.mix",  "Mix",       "Мікс",       0.0f,   1.0f,    0.50f, U::Pct }
        } } },
        { "ConvIR-ZeroLat3D", { "Простір і Ділей", 5u, {
            { 0u, "k.pre",  "IR Space",  "Простір IR", 0.0f,   7.0f,    0.0f, U::Plain },
            { 1u, "k.str",  "Stretch",   "Розтяг",     0.5f,   2.0f,    1.0f, U::Plain },
            { 2u, "k.tlt",  "Tilt Hz",   "Тон Гц",  1000.0f, 18000.0f, 9500.0f, U::Hz },
            { 3u, "k.xf",   "Crossfeed", "Кросфід",    0.0f,   1.0f,    0.35f, U::Pct },
            { 4u, "k.mix",  "Mix",       "Мікс",       0.0f,   1.0f,    0.50f, U::Pct }
        } } },
        { "SuperCloud-ShimmerWarp", { "Простір і Ділей", 5u, {
            { 0u, "k.wrp",  "Warp",      "Деформ.",    0.0f,   1.0f,    0.70f, U::Pct },
            { 1u, "k.fb",   "Feedback",  "Фідбек",     0.0f,   0.95f,   0.78f, U::Pct },
            { 2u, "k.shm",  "Shimmer",   "Шиммер",     0.0f,   1.0f,    0.65f, U::Pct },
            { 3u, "k.shf",  "Pitch st",  "Зсув пт.", -12.0f,  12.0f,   12.0f, U::Plain },
            { 4u, "k.frz",  "Freeze",    "Замороз.",   0.0f,   1.0f,    0.0f, U::Plain },
            { 5u, "k.mix",  "Mix",       "Мікс",       0.0f,   1.0f,    0.60f, U::Pct }
        } } },
        { "EchoMaster30-Groove", { "Простір і Ділей", 5u, {
            { 0u, "k.mdl",  "Echo Mod",  "Модель",     0.0f,  29.0f,    0.0f, U::Plain },
            { 1u, "k.sub",  "Subdiv",    "Час/Ритм",   0.1f,   1.0f,    0.5f, U::Plain },
            { 2u, "k.fb",   "Feedback",  "Повтори",    0.0f,   0.92f,   0.45f, U::Pct },
            { 3u, "k.fl",   "Feel ms",   "Свінг мс", -30.0f,  30.0f,    0.0f, U::Ms },
            { 4u, "k.sat",  "Tape Sat",  "Сатурац.",   0.0f,   1.0f,    0.25f, U::Pct },
            { 6u, "k.mix",  "Mix",       "Мікс",       0.0f,   1.0f,    0.50f, U::Pct }
        } } },
        { "CrystalGrain-PitchEcho", { "Простір і Ділей", 5u, {
            { 0u, "k.pit",  "Pitch st",  "Тон пт.",  -24.0f,  24.0f,   12.0f, U::Plain },
            { 1u, "k.spl",  "Splice ms", "Зерно мс",  10.0f, 400.0f,   60.0f, U::Ms },
            { 2u, "k.rev",  "Reverse",   "Реверс",     0.0f,   1.0f,    1.0f, U::Plain },
            { 3u, "k.rec",  "Recycle",   "Рецикл",     0.0f,   0.9f,    0.35f, U::Pct },
            { 4u, "k.mix",  "Mix",       "Мікс",       0.0f,   1.0f,    0.65f, U::Pct }
        } } },
        { "StereoField-MonoSafe", { "Простір і Ділей", 5u, {
            { 0u, "k.wid",  "Width",     "Ширина",     0.0f,   2.0f,    1.0f, U::Pct },
            { 1u, "k.stz",  "Stereoize", "Стерео",     0.0f,   1.0f,    0.65f, U::Pct },
            { 2u, "k.cnt",  "Center",    "Центр",      0.0f,   2.0f,    1.0f, U::Pct },
            { 3u, "k.sid",  "Sides",     "Боки",       0.0f,   2.0f,    1.0f, U::Pct },
            { 4u, "k.dly",  "Delay ms",  "Затримка",   0.0f,  25.0f,    7.5f, U::Ms }
        } } },
        { "SpatialSphere-AmbiX3D", { "Простір і Ділей", 5u, {
            { 0u, "k.az",   "Azimuth",   "Азимут °",-180.0f, 180.0f,    0.0f, U::Plain },
            { 1u, "k.el",   "Elevation", "Висота °", -90.0f,  90.0f,    0.0f, U::Plain },
            { 2u, "k.dst",  "Distance",  "Дистанц.",   0.1f,   5.0f,    1.0f, U::Plain },
            { 3u, "k.yaw",  "Head Yaw",  "Поворот", -180.0f, 180.0f,    0.0f, U::Plain },
            { 4u, "k.out",  "Out Mode",  "Формат",     0.0f,   2.0f,    1.0f, U::Plain }
        } } },

        /* 6. Playable Instruments & Stinger Rack (#46..#50) */
        { "ChronoDrums-Studio32", { "Інструменти", 6u, {
            { 0u, "k.dir",  "Direct",    "Прямий",     0.0f,   1.5f,    1.0f, U::Pct },
            { 1u, "k.oh",   "Overhead",  "Оверхед",    0.0f,   1.5f,    0.35f, U::Pct },
            { 2u, "k.rm",   "Room",      "Кімната",    0.0f,   1.5f,    0.20f, U::Pct },
            { 3u, "k.pnch", "Punch",     "Панч",       0.0f,   1.0f,    0.30f, U::Pct },
            { 4u, "k.tune", "Tune st",   "Стрій пт.",-12.0f,  12.0f,    0.0f, U::Plain }
        } } },
        { "ChronoSampler-ECC", { "Інструменти", 6u, {
            { 0u, "k.cut",  "Cutoff Hz", "Зріз Гц",  200.0f, 18000.0f, 12000.0f, U::Hz },
            { 1u, "k.res",  "Resonance", "Резонанс",   0.0f,    0.9f,     0.20f, U::Pct },
            { 2u, "k.att",  "Attack s",  "Атака",    0.001f,    1.0f,    0.008f, U::Plain },
            { 3u, "k.rel",  "Release s", "Реліз",     0.01f,    2.0f,     0.15f, U::Plain },
            { 4u, "k.pb",   "PB Range",  "Бенд пт.",   1.0f,   12.0f,     2.0f,  U::Plain }
        } } },
        { "ChronoKeys-GrandEPB3", { "Інструменти", 6u, {
            { 0u, "k.eng",  "Engine",    "Модель",     0.0f,   2.0f,    0.0f, U::Plain },
            { 1u, "k.brk",  "Bark Drv",  "Характер",   0.0f,   1.0f,    0.65f, U::Pct },
            { 2u, "k.trm",  "Tremolo",   "Тремоло",    0.0f,   1.0f,    0.25f, U::Pct },
            { 3u, "k.d16",  "16' Bar",   "16' Рег.",   0.0f,   1.0f,    0.80f, U::Pct },
            { 4u, "k.d8",   "8' Bar",    "8' Рег.",    0.0f,   1.0f,    1.00f, U::Pct },
            { 5u, "k.d4",   "4' Bar",    "4' Рег.",    0.0f,   1.0f,    0.35f, U::Pct }
        } } },
        { "PolyWave-VASynth", { "Інструменти", 6u, {
            { 0u, "k.wt",   "WT Morph",  "Хвиля",      0.0f,   1.0f,    0.50f, U::Pct },
            { 1u, "k.det",  "Detune",    "Розстр.",    0.0f,  40.0f,    8.0f, U::Plain },
            { 2u, "k.sub",  "Sub Osc",   "Саб Осц.",   0.0f,   1.0f,    0.25f, U::Pct },
            { 3u, "k.cut",  "Cutoff Hz", "Фільтр Гц",120.0f, 16000.0f, 6500.0f, U::Hz },
            { 4u, "k.res",  "Resonance", "Резонанс",   0.0f,   0.9f,    0.25f, U::Pct },
            { 6u, "k.rel",  "Release s", "Реліз",     0.01f,   2.0f,    0.18f, U::Plain }
        } } },
        { "ChronoEffectRack-Stinger", { "Інструменти", 6u, {
            { 0u, "k.m1",   "Macro 1",   "Макро 1",    0.0f,   1.0f,    0.50f, U::Pct },
            { 1u, "k.spl",  "Routing",   "Маршрут",    0.0f,   2.0f,    0.0f, U::Plain },
            { 3u, "k.stg",  "Stinger",   "Стінгер",    0.0f,   3.0f,    0.0f, U::Plain },
            { 4u, "k.slv",  "Sting Lvl", "Рівень Ст.", 0.0f,   1.0f,    0.85f, U::Pct },
            { 5u, "k.mix",  "Mix",       "Мікс",       0.0f,   1.0f,    1.0f, U::Pct }
        } } }
    };
    return kMap;
}

inline const CfxPluginCatalogInfo *cfx_catalog_info(const std::string &name) {
    const auto &m = cfx_param_catalog_map();
    const auto it = m.find(name);
    return (it != m.end()) ? &it->second : nullptr;
}

inline uint8_t cfx_plugin_category_id(const std::string &name) {
    const auto *ci = cfx_catalog_info(name);
    return ci ? ci->category_id : 3u;
}

inline const char *cfx_plugin_category_ua(const std::string &name) {
    const auto *ci = cfx_catalog_info(name);
    return ci ? ci->category_ua : "Інше";
}

inline void cfx_apply_defaults(const std::string &name, CfxShellInstance &inst) {
    const auto *ci = cfx_catalog_info(name);
    if (ci != nullptr) {
        for (const auto &p : ci->params) {
            if (p.param_idx < inst.num_params()) {
                inst.set_param_rt(p.param_idx, p.def_v);
            }
        }
    }
    /* Ensure ChronoQ-24 band 1..4 defaults are clean/flat and audible */
    if (name == "ChronoQ-24" && inst.num_params() >= 44u) {
        /* Global: out_gain=0, char=0, drive=0, fb=0, mask=0, piano=0, spec=0.8 */
        inst.set_param_rt(0u, 0.0f);
        inst.set_param_rt(6u, 0.8f);
        /* Band 0..3 enabled at flat 0.0 dB gain */
        const float freqs[4] = { 85.0f, 320.0f, 2500.0f, 9500.0f };
        for (uint32_t b = 0u; b < 4u; ++b) {
            const uint32_t base = 8u + b * 9u;
            inst.set_param_rt(base + 0u, 1.0f);     /* enabled */
            inst.set_param_rt(base + 1u, 0.0f);     /* bell */
            inst.set_param_rt(base + 2u, freqs[b]); /* freq */
            inst.set_param_rt(base + 3u, 0.0f);     /* gain = 0 dB */
            inst.set_param_rt(base + 4u, 1.2f);     /* Q */
        }
    }
    for (uint32_t s = 0u; s < 4u; ++s) inst.store_ab_slot(s);
}

inline std::string cfx_resolve_plugins_dir() {
    namespace fs = std::filesystem;
    std::vector<fs::path> cands;
#if defined(_WIN32)
    wchar_t exe_w[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, exe_w, MAX_PATH);
    if (n > 0u && n < MAX_PATH) {
        const fs::path exe_dir = fs::path(exe_w).parent_path();
        cands.push_back(exe_dir / "PlugIns_CFX");
        cands.push_back(exe_dir.parent_path() / "PlugIns_CFX");
        cands.push_back(exe_dir.parent_path() / "BroadcastDAW" / "PlugIns_CFX");
    }
    cands.push_back(fs::path(L"C:\\Program Files\\LanVid Suite\\BroadcastDAW\\PlugIns_CFX"));
    cands.push_back(fs::path(L"C:\\dev\\LanVid\\BroadcastDAW\\build-win64\\PlugIns_CFX"));
    cands.push_back(fs::path(L"C:\\dev\\LanVid\\Apps\\BroadcastDAW\\PlugIns_CFX"));
#else
    std::error_code sym_ec;
#if defined(__APPLE__)
    char mbuf[4096]{};
    uint32_t msz = sizeof(mbuf);
    if (_NSGetExecutablePath(mbuf, &msz) == 0) {
        const fs::path exe_dir = fs::path(mbuf).parent_path();
        cands.push_back(exe_dir / "PlugIns_CFX");
        cands.push_back(exe_dir.parent_path() / "PlugIns_CFX");
        cands.push_back(exe_dir.parent_path() / "Resources" / "PlugIns_CFX");
    }
#elif defined(__linux__)
    const fs::path self_exe = fs::read_symlink("/proc/self/exe", sym_ec);
    if (!sym_ec && !self_exe.empty()) {
        const fs::path exe_dir = self_exe.parent_path();
        cands.push_back(exe_dir / "PlugIns_CFX");
        cands.push_back(exe_dir.parent_path() / "PlugIns_CFX");
        cands.push_back(exe_dir.parent_path() / "share" / "BroadcastDAW" / "PlugIns_CFX");
    }
#endif
    (void)sym_ec;
    cands.emplace_back("./PlugIns_CFX");
    cands.emplace_back("../PlugIns_CFX");
    cands.emplace_back("/Applications/BroadcastDAW.app/Contents/Resources/PlugIns_CFX");
    cands.emplace_back("/usr/local/share/BroadcastDAW/PlugIns_CFX");
#endif
    std::error_code ec;
    for (const auto &d : cands) {
        if (fs::exists(d, ec) && fs::is_directory(d, ec)) {
            if (fs::exists(d / "ChronoQ-24.cfx", ec)) {
                return lanvid::fs::path_to_utf8(d);
            }
        }
    }
    return {};
}

} /* namespace daw::cfx */

#endif /* DAW_CFX_PARAM_CATALOG_HPP */
