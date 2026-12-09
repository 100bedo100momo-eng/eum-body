# ميزانيات الأداء والقياس

> المبدأ: **مفيش رقم بدون أداة قياس**. كل هدف هنا له أداة وطريقة إثبات.

---

## 1) أهداف مُصنّفة حسب الجهاز (بدل هدف واحد مستحيل)

| الفئة | مثال | Preset | الدقة | الهدف الواقعي | ملاحظة |
|---|---|---|---|---|---|
| **Low-end** | 4 cores / 4–8GB / Intel UHD 620 | Low | 1280×720 | **45–60 FPS**، 1% low ≥ 34 | native x86_64: مفيش عقوبة ترجمة |
| **Mid** | 6 cores / 16GB / Iris Xe أو GTX 1650 | Balanced | 1600×900 | **60 FPS**، 1% low ≥ 48 | الهدف الأساسي للمنتج |
| **High** | 8+ cores / 32GB / RTX 3060+ | High | 1920×1080 | **60–90 FPS** | Vulkan + quick boot |
| **Ultra** | 12+ cores / RTX 4070+ | High | 1440p | 90–120 FPS | خارج جمهور اللاعب العادي |

الأرقام دي من `estimate_fps_ceiling()` (موديل native x86_64، لا يوجد ترجمة ARM) — ومتحفظة عن قصد. لازم تتأكد بالقياس على الأجهزة الحقيقية قبل أي إعلان.

---

## 2) ميزانية زمن الإطار (16.67ms @60)

| البند | الميزانية | الأداة |
|---|---|---|
| تحويل أوامر GLES (gfxstream) | ≤ 1.5ms CPU | GPUView / ETW |
| تنفيذ UE4 (game + render thread) | ≤ 10ms | unreal stats / `Stat Unit` |
| compose (SurfaceFlinger) | ≤ 1.5ms | `dumpsys SurfaceFlinger --latency` |
| النقل للهوست + ANGLE | ≤ 2ms | GPUView |
| Present + vsync | ≤ 1.7ms | PresentMon |
| **هامش** | **≥ 2ms** | — |

الـ **frame pacing** عندنا: مواعيد ثابتة مربوطة بساعة مونوتونيك (مش `sleep(16)` كل إطار)، مع تصحيح drift. القياس في `eum bench`:
`frames=600 missed=0 mean_jitter=0.134ms p99=0.267ms` (محاكاة 2.5kHz poll — القياس الحقيقي على ويندوز بـ `CreateWaitableTimerEx(HIGH_RESOLUTION)`).

---

## 3) ميزانية الـ latency

| المرحلة | الميزانية | مُقاس؟ |
|---|---|---|
| Raw Input → ring | ≤ 300µs | جزئيًا (13ns للـ ring) |
| تحويل الإجراء | ≤ 25µs | ✅ 5ns mouse / 185ns tap |
| ring → QEMU kick | ≤ 250µs | يحتاج ويندوز |
| virtio kick → guest | ≤ 500µs | يحتاج ويندوز |
| InputFlinger dispatch | ≤ 3ms | APK القياس (`EumInputProbe`) |
| ** الإجمالي (إدخال → التطبيق)** | **≤ 4ms** | — |
| + إطار + scanout | 8–16ms | PresentMon/LDAT |
| **glass-to-photon** | **20–60ms** | LDAT / كاميرا 240fps |

> **الحد الأدنى النظري**: شاشة 60Hz = 16.7ms للإطار الواحد. أي وعد بـ"<10ms كامل" على 60Hz **كذب**. الرقم اللي بنضمنه هو **إدخال → تطبيق ≤ 4ms**، وده اللي بيفرق في الإحساس.

---

## 4) ميزانية الذاكرة

| المكوّن | Low | Balanced | High |
|---|---|---|---|
| guest RAM | 1792 (4–6GB host) / 2048 | 3072 | 4096 |
| QEMU overhead | 350 + 12% | 350 + 12% | 350 + 12% |
| gfxstream/ANGLE cache | 200 | 384 | 640 |
| UI + core | 200 | 200 | 200 |
| **الإجمالي** | **~2.9GB** ✅ | **~4.2GB** | **~5.6GB** |

✅ هدف "أقل من 3GB" بيتحقق على **Low** (وده اللي بيشغّل عليه مستخدم 4GB أصلًا)، وبيتحقق آليًا في الاختبار `memory/low-preset-under-3gb`. Balanced/High أعلى بطبيعتها — الرقم مكتوب صريح بدل ما ندّعي غير كده.

---

## 5) بروتوكول القياس (إلزامي قبل أي "تحسن")

1. **قبل/بعد** بنفس الـ replay: سجل إدخال (`InputRing` dump) + نفس المشهد (training/replay)، 3 مرات، median.
2. سجّل: avg FPS, 1% low, frame time p99, GPU busy, CPU per thread, RSS, handles, درجة الحرارة.
3. الأدوات: PresentMon (`--process_name qemu-system-x86_64.exe`)، WPA (CPU/GPU)، GPUView (queues)، HWiNFO (حرارة).
4. أي PR بيلمس مسار ساخن لازم يرفق جدول قبل/بعد.
5. soak 3 ساعات: `scripts/soak.ps1` بيجمع كل 30 ثانية ويكتب CSV + حكم pass/fail آلي.

---

## 6) تحسينات مرتبة بالتأثير/التكلفة

| # | التحسين | التأثير | التكلفة |
|---|---|---|---|
| 1 | إلغاء نسخ الـ framebuffer (blob resources + shared texture) | كبير | متوسط |
| 2 | frame queue depth = 1 + VSync off | متوسط | صغير |
| 3 | رفع أولوية خيوط الإدخال + poll 250µs | متوسط | صغير |
| 4 | تقليل الصورة (Android 9 بدل 11 على الضعيف) | متوسط | صغير |
| 5 | WASAPI بدل dsound | صغير (صوت فقط) | متوسط |
| 6 | tuning لـ SurfaceFlinger frames in flight | متوسط | متوسط |
| 7 | تفريغ الكاش عند الخمول | صغير (يمنع التدهور) | صغير |
