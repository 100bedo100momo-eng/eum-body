# EUM — محاكي Android (x86_64) خفيف لألعاب الموبايل على Windows

> **قرار المنتج (ج): EUM بيستهدف ألعاب أندرويد المبنية لـ x86_64 الأصلية.** مش بنوزّع أي طبقة ترجمة ARM، ومش بنستهدف لعبة معيّنة. ده حلّ المانع القانوني الوحيد اللي كان في تقرير الجدوى، وخلى هدف الأداء واقعي.

| | |
|---|---|
| **الواجهة** | Win32 أصلية (`eum_ui.exe`) — بدون Qt، بدون .NET، بدون أي DLL خارجي |
| **الـ Core** | C++20، صفر اعتماديات خارجية (JSON مكتوب عندنا) |
| **الاختبارات** | **416 فحص** — ناجحة على g++ (Linux/CI) وMSVC (Windows/CI) |
| **الترخيص** | Apache-2.0 للكود، مع التزامات QEMU GPLv2 موثّقة |

---

## 1) إيه اللي اتصلّح فعليًا (المشاكل العشرة من التقرير)

| # | المشكلة الأصلية | الحل المنفَّذ في الكود |
|---|---|---|
| 1 | ترجمة ARM = مانع قانوني | **قرار ج**: `check_guest_abi()` + أمر `eum abi` + فحص في التشخيص؛ صورة/لعبة ARM-only بتُرفض برسالة مفهومة بدل ما تشتغل بـ 3 FPS |
| 2 | "60 FPS على Low-end" غير واقعي | إعادة معايرة `estimate_fps_ceiling()` لموديل **native x86_64** (مفيش عقوبة ترجمة) + تحتلفئات واضحة لكل فئة جهاز |
| 3 | "RAM < 3GB" مستحيل على Balanced | Low بيتحول تلقائيًا لـ 1792MB على أجهزة ≤ 6GB، وموديل الذاكرة بقى **2968MB** لـ Low (تحت 3 جيجا فعليًا) |
| 4 | "Input < 10ms" ملتبس | فصلنا الرقمين صراحةً: إدخال→تطبيق **~1.6ms** (مقيس) vs **glass-to-photon 20–60ms** (بطبيعة vsync) |
| 5 | Quick Boot بيبوظ بصمت | **savevm/loadvm حقيقي عبر QMP** (`docs/14`): أي تغيير في الأنوية/الذاكرة/GPU **يبطّل** الـ snapshot ويُعلن الإقلاع البارد، الـ snapshot بيتكتب بس بعد جلسة > 30 ثانية، وزمن الاستئناف **مقيس ومعروض** مقابل ميزانية 10 ثواني |
| 6 | توافق كروت الشاشة | `gpu_fallback_chain()` — سلسلة مرتّبة (Vulkan/D3D11 gfxstream → virgl) مع سبب لكل خطوة |
| 7 | إنذارات Antivirus | بناء reproducible (`/Brepro`, صفر packers) + static CRT (مفيش DLLs مشبوهة) + توقيع في `package.ps1` |
| 8 | صور ضخمة | ميزانية الحجم مثبتة في `package.ps1` (يفشل لو > 1.5GB) + `docs/03` قائمة حذف مفصّلة |
| 9 | إعدادات معقدة | preset واحد بنقرة + Advanced مخفي افتراضيًا في الواجهة |
| 10 | مفيش exe فعلي | **`eum_ui.exe` + `eum.exe` بيتبنوا فعليًا** على Windows runner ويترفعوا كـ Release assets |

---

## 2) الـ Artifacts الجاهزة

من الـ Release / CI artifacts:

| الملف | إيه هو |
|---|---|
| `eum_ui.exe` | الواجهة الكاملة: تشغيل، **صفحة تطبيقات وتسطيب APK بالسحب والإفلات**، محرر أزرار بالسحب، إعدادات، تشخيص، HUD |
| `eum.exe` | CLI: `doctor` / `plan` / `keymap` / `abi` / `bench` / `lat` / `apk` / `quickboot` |
| `eum_tests.exe` | 416 فحص — تقدر تشغّله بنفسك |

**مفيش تثبيت مطلوب**: static CRT، مفيش VC++ redist، مفيش Qt DLLs. شغّل `eum_ui.exe` مباشرة.

```powershell
.\eum_ui.exe                 # الواجهة
.\eum.exe doctor --ar        # تشخيص بالعربي
.\eum.exe plan --preset balanced --image C:\EUM\images\system.qcow2
.\eum.exe abi "x86_64,x86"   # بوابة قرار ج
.\eum.exe quickboot status --port 40000
```

## 3) إيه اللي لسه محتاج حاجات خارجية

| المكوّن | الحالة | المطلوب |
|---|---|---|
| `qemu-system-x86_64.exe` (fork) | الباتشات **جاهزة ومتحققة** (`qemu-patch/0001`, `0002`) بس **الترجمة لسه** | `scripts/build-qemu-fork.sh` على ويندوز+MSYS2 → المخرجات في `qemu\` جنب الـ exe (`docs/11`) |
| gfxstream | بره نطاق upstream 8.2.0 | فرع Android Emulator fork لاحقًا (`docs/08`) |
| صورة Android x86_64 | مش مضمّنة | `android/fetch_aosp.sh` على آلة لينكس، أو استيراد صورة x86_64 موجودة |
| توقيع رقمي | الكود جاهز | شهادة EV / Azure Trusted Signing |
| قياس glass-to-photon | الأداة مش موجودة هنا | LDAT أو كاميرا 240fps |

الواجهة **بتقول ده بنفسها**: لو `qemu\` مش موجود، بتشرح المشكلة بدل ما تفشل بصمت. التشخيص والإعدادات والمحرر شغالين بالكامل بدون QEMU.

### حالة الباتشات (تفصيل)

```bash
./scripts/verify-qemu-patches.sh        # بينزّل v8.2.0 ويطبّق الباتشات ويتحقق من الـ qapi → PASS
```

* `0001` = chardev `eum-input`: حزم 24 بايت على named pipe → inject مباشر،
  بدون JSON ولا socket. البروتوكول في `docs/12-qemu-input-protocol.md`، ومثبت
  باختبار ABI في `core/tests/test_main.cpp`.
* `0002` = `audiodev wasapi`: shared/exclusive، نسخة واحدة للـ buffer، + capture.
* اختبار يدوي بدون الـ UI: `python scripts/eum-input-send.py --tap 0.5 0.5`.

---

### Quick Boot (savevm عند الخروج، استئناف مقيس < 10 ثواني)

قفل الـ VM = `stop → savevm quickboot → cont` عبر QMP؛ تشغيلها تاني =
`info snapshots → stop → loadvm quickboot → cont` مع **قياس الزمن وعرضه**.
التفاصيل الكاملة: [`docs/14-quick-boot.md`](docs/14-quick-boot.md).

```bash
eum quickboot save   --port 40000 --session-ms 90000   # حفظ فوري (لو الجلسة > 30 ثانية)
eum quickboot status --port 40000                      # الـ snapshots على الـ VM
eum quickboot drop   --port 40000                      # مسح الـ snapshot
```

* `config_hash` بيحمي من استئناف حالة مش مطابقة للإعداد الحالي (أنوية/ذاكرة/GPU/دقة).
* جلسة < 30 ثانية = مفيش snapshot (عن قصد: الضيف لسه ما خلّصش إقلاع).
* الاستئناف بيتم عبر QMP مش `-loadvm` على سطر الأوامر، عشان snapshot
  ناقص يعمل إقلاع بارد بدل ما يمنع الـ VM من إنها تقلع.

---

### تسطيب APK (سحب وإفلات + Split APKs + شريط تقدّم حقيقي)

صفحة **التطبيقات و APK**: اسحب `.apk` واحد أو حزمة كاملة
(`base.apk` + `split_config.*.apk`) → بيتسطّبوا في **جلسة pm واحدة**
(`install-create → install-write × N → install-commit`) جوه أندرويد عبر adb.

* أجزاء ARM (`arm64_v8a`, `armeabi-v7a`) **بتتخطى قبل الرفع** — مفيش
  `INSTALL_FAILED_NO_MATCHING_ABIS` مفاجئ (قرار ج).
* الشريط بيتحرك بعدد البايتات اللي اتسلّمت فعلًا لـ `adb exec-in`، مش مؤقت.
* كل رسالة فشل مترجمة (`docs/13-apk-install.md`).

```bash
eum apk install "C:\games\game.apk"                 # ملف واحد
eum apk install base.apk split_config.x86_64.apk    # حزمة
eum apk install --dir "C:\dumps\mygame"             # كل *.apk في مجلد
eum apk install game.apk --dry-run                  # اطبع أوامر pm بدون تنفيذ
eum apk list                                        # التطبيقات المتسطّبة
```

المتطلبات: `platform-tools\adb.exe` جنب الـ exe (أو `EUM_ADB`)، وصورة فيها
`service.adb.tcp.port=5555` (مضبوط في `android/device/eum/props.mk`).

---

## 4) الخلاصة المعمارية

```
eum_ui.exe (Win32/GDI)  ─┐
eum.exe (CLI)           ─┼──► eum-core (C++20)  ──► QEMU (WHPX + gfxstream) ──► Android x86_64
eum_tests.exe           ─┘        │
                                  ├─ probe_host(): BIOS/WHPX/GPU/Power/Disk
                                  ├─ keymap: بروفايلات + حساسية لكل scope + بوابة الماكرو
                                  ├─ input: RAW → ring (13ns) → virtio-input
                                  ├─ vmm: سطر QEMU + config_hash + snapshot
                                  ├─ quickboot: savevm/loadvm عبر QMP + ميزانية 10 ثواني
                                  ├─ adb: install-create/write/commit + فلترة أجزاء ARM
                                  └─ diagnostics: تقرير ثنائي اللغة مع أوامر جاهزة للنسخ
```

تفاصيل أكتر: [`docs/01-feasibility-report.md`](docs/01-feasibility-report.md) · [`docs/02-architecture.md`](docs/02-architecture.md) · [`docs/13-apk-install.md`](docs/13-apk-install.md) · [`docs/14-quick-boot.md`](docs/14-quick-boot.md) · [`docs/10-windows-build-and-release.md`](docs/10-windows-build-and-release.md)

---

## 5) مبادئ غير قابلة للتفاوض

1. **مفيش غش.** أي ماكرو بيلمس التصويب/الإطلاق بيترفض في الكود (`audit_macros`) — وفي CI فيه job بيفشل لو بروفايل فيه anti-recoil اتقبل.
2. **مفيش إخفاء للمحاكي.** ممنوع تعديل بصمات الجهاز/المنتج بغرض التمويه.
3. **مفيش تليمتري افتراضي.** مفيش تحليلات ولا تتبع؛ التقارير opt-in بمحتوى مرئي.
4. **الأرقام بتتقاس.** كل ادعاء أداء معاه أداة قياس (docs/05).
5. **صفر اعتماديات في الـ core** → build قابل للتكرار وتدقيق بسيط.

## ⚠️ إخلاء مسؤولية

EUM مش تابع لأي ناشر ألعاب. الألعاب ممكن تكشف المحاكيات وتقيّد أو تحظر الحسابات — والقرار بيرجع للناشر. EUM مش بيدّعي إنه لعبة معيّنة، ومش بيعدّل ملفات أي لعبة، ومفيهوش أي آلية للتحايل على الكشف.

## الترخيص

كود EUM: Apache-2.0 (`LICENSE`). التزامات المكوّنات المضمّنة (QEMU GPLv2، AOSP، gfxstream، ANGLE) في [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md).
