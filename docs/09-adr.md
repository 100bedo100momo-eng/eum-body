# قرارات معمارية (ADRs)

## ADR-0001: البناء فوق fork الـ Android Emulator من QEMU (مش QEMU upstream)
**السياق:** محتاجين gfxstream + quick boot (بحالة GPU) + goldfish devices + native bridge.
**القرار:** fork الـ emulator QEMU + 3 patches بتاعتنا فقط.
**البدائل:** upstream QEMU (ناقص gfxstream/quickboot)، crosvm (ناقص GLES كامل).
**العواقب:** +التزام GPLv2 كامل، صيانة دمج مستمرة (مهندس واحد)، لكن −2 سنة تطوير.

## ADR-0002: WHPX افتراضي، AEHD fallback
**السياق:** 80% من المستخدمين عندهم Hyper-V/WSL2/Docker.
**القرار:** WHPX أولًا؛ AEHD فقط لو WHPX غير متاح وHyper-V مقفول؛ TCG مرفوض.
**العواقب:** خسارة 5–20% أداء مقابل صفر تعارض تثبيت — صفقة رابحة للمستخدم العادي.

## ADR-0003: Android 11 (API 30) x86_64
**القرار:** صورة أساسية 11، Lite=9، تجريبي=13.
**السبب:** أنضج native bridge + توازن RAM/حجم/توافق.
**مراجعة:** لو الترجمة اتغيرت أو التراخيص اتظبطت، نعيد التقييم.

## ADR-0004: gfxstream + ANGLE (D3D11 افتراضي، Vulkan خيار)
**القرار:** gfxstream أساس، virgl fallback تجريبي، passthrough خارج النطاق.
**السبب:** المسار الوحيد المُثبت على ويندوز لـ GLES حديثة + صفر نسخ للـ textures.

## ADR-0005: WASAPI audiodev مخصص
**السياق:** dsound 40–80ms، sdl مش دقيق.
**القرار:** patch `audiodev wasapi` (shared low-latency 10ms / exclusive اختياري) + ساعة من الصوت للـ timer، وpacing على vsync.
**العواقب:** patch إضافي للـ fork؛ منخفض المخاطر لأنه معزول.

## ADR-0006: C++20 للـ core + Qt6 Quick للـ UI
**البدائل:** Rust (FFI مع QEMU)، C#/WPF (FFI + وزن).
**القرار:** C++20 (نفس لغة الـ patches، صفر FFI على المسار الساخن) + QML للـ RTL/overlay.
**العواقب:** إدارة ذاكرة يدوية → قواعد صارمة (RAII، صفر تخصيص على المسار الساخن) + sanitizers في CI.

## ADR-0007: صفر اعتماديات خارجية في الـ core
**السياق:** reproducibility + صغر الحجم + سهولة تدقيق أمني.
**القرار:** JSON parser مِلكنا، مفيش boost/fmt/serde، اختبارات بدون إطار.
**العواقب:** كود أكتر عندنا، لكن build ثابت على أي منصة وبدون شبكة.

## ADR-0008: مفيش أي ميزة تحايل على كشف المحاكي
**القرار:** ممنوع تعديل بصمات المنتج/الجهاز بغرض التمويه؛ ممنوع hooking.
**السبب:** أخلاقي + قانوني (ToS) + عملي (Tencent بتحدّث الكشف أسبوعيًا).
