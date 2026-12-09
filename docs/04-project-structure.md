# هيكل المشروع والأدوات

## 1) الشجرة

```
eum-body/
├── README.md                     ← نظرة عامة + تحذيرات قانونية (عربي/إنجليزي)
├── LICENSE                       ← Apache-2.0 لكودنا
├── THIRD_PARTY_LICENSES.md       ← التزامات GPL/Apache/BSD/LGPL
├── docs/
│   ├── 01-feasibility-report.md  ← تقرير الجدوى والمعمارية (الخطوة 1)
│   ├── 02-architecture.md
│   ├── 03-image-build.md         ← AOSP + ترجمة ARM + تراخيص
│   ├── 04-project-structure.md   ← هذا الملف
│   ├── 05-performance-budgets.md
│   ├── 06-legal-risk-no-cheat.md
│   ├── 07-acceptance-test-plan.md
│   ├── 08-roadmap.md
│   └── 09-adr.md                 ← قرارات معمارية مرقّمة
├── CMakeLists.txt                ← يبني eum_ui.exe + eum.exe + eum_tests.exe
├── core/                         ← C++20، صفر اعتماديات خارجية
│   ├── CMakeLists.txt            ← build ويندوز (MSVC) + لينكس
│   ├── build.sh                  ← build سريع بدون cmake (CI/تطوير)
│   ├── include/eum/
│   │   ├── json.hpp              ← JSON مكتوب عندنا (بدون deps)
│   │   ├── issue.hpp             ← Severity/Issue ثنائي اللغة
│   │   ├── keymap.hpp            ← البروفايلات + محرر الأزرار + سياسة الماكرو
│   │   ├── input.hpp             ← حساسية/ستيك/لمس/FramePacer/ميزانية latency
│   │   ├── ring.hpp              ← SPSC ring + ABI الحزمة (24 بايت)
│   │   ├── config.hpp            ← HostFacts + Presets + التحقق
│   │   ├── vmm.hpp               ← توليد سطر QEMU + اختيار المسرّع
│   │   └── diagnostics.hpp       ← محرك الفحص
│   ├── src/                      ← التنفيذ + platform/probe.cpp
│   │   └── platform/windows/     ← raw input + WASAPI + launcher (ويندوز)
│   ├── apps/eum_cli.cpp          ← doctor/plan/keymap/bench/lat
│   └── tests/test_main.cpp       ← 130 فحص بدون إطار خارجي
├── app/win32/main.cpp            ← الواجهة الفعلية (Win32/GDI، بدون Qt)
├── ui/                           ← Qt6 Quick (مسار اختياري -DEUM_WITH_QT=ON)
│   ├── CMakeLists.txt
│   ├── src/backend.cpp/.hpp      ← QML ↔ core bridge
│   └── qml/{Main,KeyMapper,FirstRun,Settings,Diagnostics,Hud}.qml
├── qemu-patch/                   ← patches الـ fork (GPLv2)
│   ├── README.md
│   └── eum-input-chardev.c       ← كود مرجعي للـ chardev
├── android/                      ← سكربتات بناء الصورة (تشغيل على Linux)
│   ├── fetch_aosp.sh
│   └── device/eum/{packages.mk,props.mk,README.md}
├── installer/eum.nsi             ← NSIS + توقيع
├── scripts/{build.ps1,package.ps1,soak.ps1}
└── .github/workflows/ci.yml      ← لينكس (build+tests) + ويندوز (MSVC)
```

## 2) المكتبات والأدوات — ليه كل واحدة

| الأداة/المكتبة | الاستخدام | ليه هي |
|---|---|---|
| **QEMU (goldfish fork)** | VMM | gfxstream + quickboot + goldfish devices جاهزين (ADR-0001) |
| **WHPX** | تسريع | يتعايش مع Hyper-V/WSL2 (ADR-0002) |
| **gfxstream + ANGLE** | GPU | مسار جوجل المُثبت على ويندوز (ADR-0004) |
| **WASAPI** | صوت | أقل latency من dsound، بدون درايفر إضافي |
| **Qt 6.5 LTS (Quick)** | UI | RTL/عربي + overlay + ترخيص LGPL ديناميكي |
| **CMake + MSVC 2022** | build ويندوز | ربط QEMU/Qt، `/Brepro` للـ reproducibility |
| **NSIS 3** | installer | صغير، سكربت واضح، uninstall نظيف |
| **Signtool / Azure Trusted Signing** | توقيع | تقليل إنذارات SmartScreen/AV |
| **PresentMon + GPUView + WPA** | قياس | FPS/frame time/GPU queues (مجانية من مايكروسوفت/Intel) |
| **LDAT أو كاميرا عالية السرعة** | glass-to-photon | القياس الوحيد الصادق للنهاية-للنهاية |
| **GoogleTest** (اختياري) | لو حبينا نوسّع | الحالي مفيش إطار — عشان صفر deps؛ سهل نضيفه في CI |

## 3) أوامر العمل الحالية (تعمل الآن)

```bash
cd core && ./build.sh          # g++ 12 / C++20
./build/eum_tests              # 130 فحص
./build/eum doctor --ar        # تشخيص بالعربي
./build/eum plan --preset balanced --image C:/EUM/images/system.qcow2
./build/eum keymap export-default pubg.json && ./build/eum keymap validate pubg.json
./build/eum bench --events 2000000
```

ويندوز (لما تحط MSVC + Qt):

```powershell
powershell -File scripts/build.ps1 -Config Release   # core + UI
powershell -File scripts/package.ps1                 # dist/ + installer
```

## 4) قواعد الكود (مفروضة في المراجعات)

1. **صفر تخصيص ذاكرة** على مسار الإدخال (كل buffers ثابتة).
2. كل نص للمستخدم **ثنائي اللغة في طبقة الموديل** (مش في الـ QML).
3. كل قرار أداء/توافق **مُختبَر** (tests أو قياس موثّق).
4. أي ميزة تلمس التصويب/الارتداد **مرفوضة في المراجعة** ومرفوضة آليًا (`audit_macros`).
5. مفيش `#ifdef _WIN32` في منطق الأعمال — الكود المشترك بيتعمله اختبار على لينكس.
