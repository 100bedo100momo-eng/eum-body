# خارطة الطريق (8 مراحل)

| # | المرحلة | المخرج | جهد تقديري | توقف خارجي |
|---|---|---|---|---|
| 1 | **تقرير جدوى ومعمارية** | `docs/01..04` + قرارات ADR | ✅ منتهية (هذا الـ repo) | — |
| 2 | **الهيكل + Prototype core** | `core/` (C++20) + 130 فحص + CLI | ✅ منتهية | — |
| 3 | **VM حقيقي على ويندوز** | QEMU fork build + WHPX + صورة Android على جهاز حقيقي | 3–5 أسابيع | Linux build host / صورة |
| 4 | **Input pipeline ويندوز** | raw input + ring + virtio-input + قياس latency | 2–3 أسابيع | patch QEMU |
| 5 | **Key Mapper + Profiles** | overlay + drag&drop + حساسية لكل scope + JSON | 3–4 أسابيع | Qt6 |
| 6 | **UI + Diagnostics** | wizard عربي + settings + أدوات فحص | 3 أسابيع | — |
| 7 | **تحسين الأداء** | profiling + إزالة نسخ + تقليل الصورة | 4–6 أسابيع | قياس على 3 أجهزة |
| 8 | **Installer + توقيع + إصدار** | NSIS + EV sign + auto-update + uninstall نظيف | 2–3 أسابيع | شهادة توقيع |

**الحرجة (critical path):** 3 → 4 → 7. الباقي ممكن يتوازى.

---

## بوابات Go/No-Go

| البوابة | قبل | الشرط |
|---|---|---|
| G0 | مراجعة الصورة/الترجمة وقانوني | مسار ترخيص مكتوب أو قرار "bring your own image" + مراجعة GPL |
| G1 | بعد المرحلة 3 | قياس على جهاز A: إقلاع ≤10s من snapshot، 30 FPS @720p، صفر crash |
| G2 | بعد المرحلة 4 | إدخال→تطبيق ≤4ms مقاس بـ APK القياس، وليس تقدير |
| G3 | قبل 1.0 | soak 3h pass + توقيع + سياسة خصوصية + تحذير الحظر ظاهر |

---

## ما تم تسليمه في هذه الجلسة

- تقرير الجدوى والمعمارية + 6 قرارات ADR.
- هيكل مشروع كامل + أدوات.
- Prototype C++ عامل ومُختبَر: JSON، بروفايلات، محرر أزرار (موديل)، حساسية، ستيك، لمس، frame pacing، ring، presets، plan QEMU، تشخيصات.
- UI QML كامل (يحتاج Qt6 SDK للتشغيل).
- كود ويندوز مرجعي: raw input، WASAPI، launcher.
- Patch مرجعي للـ QEMU + installer NSIS + CI.
