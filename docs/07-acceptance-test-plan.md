# خطة اختبار القبول

كل معيار من طلبك → طريقة قياس + أداة + معيار نجاح مُعاد صياغته ليكون **قابل للإثبات**.

---

## 1) جدول المعايير

| # | المعيار الأصلي | كيف نقيسه بالظبط | النجاح | الواقعية |
|---|---|---|---|---|
| 1 | إقلاع < 10s | `QPC` من spawn إلى أول Present كامل، 5 مرات، median | **median ≤ 8s** من snapshot، أول إقلاع بارد ≤ 40s | ⚠️ جزئي |
| 2 | 60 FPS على Low-end | PresentMon 10 دقائق، avg + 1% low | Low: **45–60 FPS** (1% low ≥34). Mid/High: 60–90 | ⚠️ واقعي على ألعاب x86_64 خفيفة/متوسطة؛ ألعاب UE4 تقيلة هتقل |
| 3 | Input latency < 10ms | (أ) APK القياس بيسجّل `eventTime` مقابل TSC من الـ ring، (ب) LDAT للنهاية | إدخال→تطبيق **≤4ms**، glass-to-photon ≤ 3 إطارات | ✅ مع إعادة تعريف |
| 4 | RAM < 3GB أثناء اللعب | `GetProcessMemoryInfo` على qemu+eum، commit + working set | Low ≤ **3.0GB** (موديل: 2.9) | ✅ محسوب ومختبَر |
| 5 | 3 ساعات بلا كراش/تسريب | `scripts/soak.ps1`: لعب آلي 3h، sample كل 30s | RSS +≤8%، FPS -≤5%، صفر crash، handles +≤50 | ✅ هدف معقول |
| 6 | صفر إعلانات/تليمتري | مراجعة كود + `netstat`/Wireshark أثناء جلسة | صفر اتصالات بدون opt-in | ✅ |
| 7 | 3 فئات أجهزة | مصفوفة تحت | pass/fail لكل فئة | ✅ |
| 8 | Key mapper كامل | اختبار يدوي + استيراد/تصدير JSON | كل الأنواع شغالة (سحب/إفلات في `eum_ui.exe`) | ✅ |
| 11 | **ABI gate** | `eum abi "arm64-v8a"` + تشغيل لعبة ARM | رفض صريح + شرح، صفر crash | ✅ قرار ج |
| 9 | مفيش غش | `eum keymap validate` + مراجعة | صفر ماكرو قتالي ممكن | ✅ |
| 10 | حجم < 1.5GB | `du -sh dist/` | ≤1.5GB | ✅ |

---

## 2) مصفوفة الأجهزة (الحد الأدنى)

| # | المواصفات | الغرض | المعيار |
|---|---|---|---|
| A | i5-8250U, 4c/8t, 8GB, UHD 620, SSD | Low-end | 720p Low ≥ 30 FPS، إقلاع سريع ≤ 10s |
| B | Ryzen 5 5600H, 6c/12t, 16GB, Iris Xe / GTX 1650 | Mid | 900p Balanced ≥ 60 FPS |
| C | i7-13700K, 16c, 32GB, RTX 4070 | High | 1080p ≥ 90 FPS + Vulkan |
| D | جهاز فيه Hyper-V + WSL2 + Memory Integrity شغالين | تعايش | WHPX يشتغل بدون تعطيل أي حاجة |
| E | جهاز Virtualization مقفول من BIOS | رسائل الخطأ | يمنع التشغيل برسالة عربية + خطوات |
| F | ويندوز 11 24H2 نظيف | توافق | صفر إنذار SmartScreen بعد التوقيع |

---

## 3) اختبارات آلية (تعمل في CI)

| الاختبار | الملف | الحالة |
|---|---|---|
| JSON/profiles round-trip | `core/tests/test_main.cpp` | ✅ 130 فحص |
| سياسة الماكرو (رفض anti-recoil) | نفس الملف | ✅ |
| خطية الحساسية بدون تسارع | نفس الملف | ✅ |
| عدم تسريب slot اللمس | نفس الملف | ✅ (كان bug وحقيقي واتصلح) |
| SPSC ring تحت حمل متعدد الخيوط (1M حزمة) | نفس الملف | ✅ |
| Frame pacer p99 | نفس الملف | ✅ |
| توليد سطر QEMU + اختيار المسرّع | نفس الملف | ✅ |
| Diagnostics (سليم/مكسور/خطة طاقة) | نفس الملف | ✅ |

**اللي مش آلي هنا وبيحتاج ويندوز:** raw input الحقيقي، WASAPI، GPU state restore، soak 3 ساعات.

**Quick Boot:** السياسة وتسلسل QMP (`stop → savevm → cont` و`stop → loadvm → cont`)
والميزانية (10 ثواني) وحفظ الـ metadata **آليين** دلوقتي ضد QMP وهمي على loopback
(`quickboot/*` في `core/tests/test_main.cpp`). اللي لسه محتاج ويندوز+QEMU حقيقي هو
الزمن الفعلي على جهاز معيّن (`eum quickboot save --port N`).

---

## 4) سكربت soak (ملخص)

```powershell
# scripts/soak.ps1
# 1) يشغّل eum مع replay script (حركة + تصويب + قوائم) لمدة 3 ساعات
# 2) كل 30 ثانية: RSS, handles, CPU, GPU busy, FPS من PresentMon
# 3) يكتب soak-<timestamp>.csv + حكم نهائي:
#    PASS لو: RSS نمو <= 8% AND p1_fps >= 0.9*p1_fps_start AND crash == 0
```

---

## 5) تعريف "منتهي" لكل مرحلة

| المرحلة | Definition of Done |
|---|---|
| Prototype | VM يقلع + إدخال بيوصل + FPS مقاس موثّق |
| Alpha | المحرر كامل + presets + diagnostics + installer |
| Beta | soak 3h pass على A وB + توقيع + تحديثات |
| 1.0 | مصفوفة A–F كاملة + مراجعة قانونية + الصورة/الترخيص محسوم |
