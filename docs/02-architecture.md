# الخطة المعمارية — EUM Emulator

يشرح ده إزاي المكوّنات بتتكلم مع بعض، وإيه القرارات اللي بتحكم الـ latency والـ footprint.

---

## 1) لماذا C++20 + Qt 6 Quick (ADR-0006)

| المعيار | C++20 + Qt Quick | Rust + Slint/egui | C# WPF |
|---|---|---|---|
| التكامل مع QEMU (C) | ✅ مباشر | ⚠️ FFI لكل حاجة | ⚠️ FFI |
| نفس اللغة للـ core والـ patches | ✅ | ❌ | ❌ |
| Overlay سريع فوق اللعبة | ✅ (QML + D3D interop) | ✅ | متوسط |
| RTL/عربي جاهز | ✅ (QML layoutMirroring + HarfBuzz) | ⚠️ | ✅ |
| التوزيع والحجم | جيد (Qt DLLs ~40MB) | ✅ أفضل | جيد |
| المهارة المتاحة في السوق | ✅ عالية | متوسطة | عالية |
| الترخيص | LGPLv3 (dynamic link) أو تجاري | MIT/Apache | MIT |

القرار: **C++20** للـ core (نفس لغة الـ QEMU patches → أصفار FFI على المسار الحرج)، **Qt 6 Quick** للـ UI مع **ربط ديناميكي** للالتزام بـ LGPL (بدون static linking، مع إتاحة استبدال الـ Qt DLLs).
> Prototype الحالي في `core/` مكتوب بـ **صفر اعتماديات خارجية** (JSON parser مِلكنا، بدون boost/serde) — عشان الـ build يبقى قابل للتكرار وآمن للتدقيق.

---

## 2) هيكل العمليات (Process model)

```
eum.exe (UI + core)
 ├─ Threads: UI, RawInput, InputKick, Telemetry, Pacer
 └─ Child process: qemu-system-x86_64.exe  (لكل instance)
      ├─ QMP pipe  →  تحكم (تشغيل/إيقاف/snapshot/إحصاءات)
      ├─ eum-input pipe →  ring buffer (لمس/كيبورد)
      ├─ gfxstream shared memory →  framebuffer/textures (no copies)
      └─ WASAPI shared memory →  audio ring
```

- **ليه عملية منفصلة؟** لو الـ guest أو QEMU كراش، الـ UI بيفضل حي ويعرض "استعادة" — وده يقلل "crash = فقدان كل حاجة".
- **ليه pipes مش sockets؟** أسرع على ويندوز (kernel object، مفيش TCP stack) وأسهل في الأذونات (ACL للمستخدم الحالي).
- **عزل الـ instances:** كل instance له: overlay qcow2 + pipes + QMP + preset. مفيش shared state بينهم غير الصورة الأساسية (read-only).

---

## 3) بروتوكول الإدخال (host ↔ QEMU)

`InputPacket` — 24 بايت، ترتيب ثابت موثّق في `core/include/eum/ring.hpp`:

| الحقل | النوع | المعنى |
|---|---|---|
| `qpc_us` | int64 | QueryPerformanceCounter بالميكروثانية |
| `type` | u16 | 0=لمس، 1=كيبورد، 2=تبديل وضع (لعب/قوائم)، 3=heartbeat |
| `slot` | u8 | slot اللمس 0..9 |
| `phase` | u8 | down/move/up |
| `pressure` | u16 | ضغط اللمس |
| `flags` | u16 | محجوز |
| `x`,`y` | f32 | إحداثيات مُطبّعة 0..1 |

قواعد:
- **SPSC** (منتج واحد/مستهلك واحد)، قوة 4096، `memory_order` acquire/release، صفر locks.
- لو الـ ring اتملى: **نسقط العينة ونعدّها** — عمرنا ما نعمل block على خيط الإدخال.
- الدمج (coalescing) للـ joystick فقط: الحركة الوسيطة مش مهمة، آخر قيمة هي المطلوبة. **السوايب مش بتتدمج** (كل Move لازم يوصل).

قياس فعلي من `eum bench` (بيئة التطوير):
```
spsc ring push+pop       :     12.9 ns/packet
mouse->camera            :      5.0 ns/event
tap->touch events        :    184.9 ns/tap
frame pacer (60Hz, 10s)  : frames=600 missed=0 p99_jitter=0.267 ms
```

---

## 4) دورة حياة الـ VM

```mermaid
stateDiagram-v2
    [*] --> Wizard: أول تشغيل
    Wizard --> Diagnostics: فحص BIOS/WHPX/GPU/Power
    Diagnostics --> ColdBoot: كل حاجة تمام
    Diagnostics --> Blocked: virtualization مقفول
    ColdBoot --> Running: 25-40s (أول مرة فقط)
    Running --> QuickBoot: حفظ snapshot بعد الإقلاع
    QuickBoot --> Running: 3-8s
    Running --> Paused: Alt+Tab / F9
    Running --> Crashed: guest/QEMU كراش
    Crashed --> QuickBoot: استعادة تلقائية (مرة واحدة)
    Crashed --> ColdBoot: fallback بعد فشل الاستعادة
    Running --> [*]: إغلاق نظيف (snapshot + تنظيف)
```

---

## 5) طبقة الإعدادات والـ Presets

```cpp
VmConfig make_config(HostFacts, Preset);   // presets + قيود الجهاز
std::vector<Issue> validate_config(...);   // مشاكل قابلة للعرض بالعربي
QemuPlan build_plan(VmConfig, HostFacts);  // سطر QEMU كامل + ملاحظات
```

قواعد فرضها الكود (مش نصائح):
- `cores ≤ physical_cores - 1` — نسيب نواة للـ input/render.
- `ram ≤ 60%` من المتاح.
- `fps_cap > 60` على غير High → تحذير.
- Intel → D3D11/ANGLE افتراضيًا؛ NVIDIA/AMD → Vulkan.
- `Quick Boot` مفتوح افتراضيًا مع fallback بارد.

مثال مخرج حقيقي (`eum plan`):
```
# preset=balanced cores=3 ram=3072MB 1600x900@240 fps=60 accel=whpx gfx=d3d11
qemu-system-x86_64.exe -machine q35,usb=off,vmport=off,smm=off -accel whpx -cpu max
  -smp 3,cores=3,threads=1,sockets=1 -m 3072 ... -device virtio-multitouch-pci,chardev=in0
  -audiodev wasapi,id=aud0,exclusive=off,buffer-ms=10 ... -qmp tcp:127.0.0.1:40000,server,nowait
```

> الـ Quick Boot **مش** `-loadvm` على سطر الأوامر: الواجهة بتتأكد من الـ
> snapshot عبر QMP الأول، وبعدين `stop → loadvm → cont` وبتقيس الزمن
> (`docs/14-quick-boot.md`). كده snapshot ناقص/قديم بيعمل إقلاع بارد، مش
> فشل تشغيل.

---

## 6) طبقة الإدخال داخل الـ core

| المكوّن | المسؤولية | ضمانة مُختبرة |
|---|---|---|
| `SensitivityModel` | raw counts → درجات كاميرا، لكل حالة scope | خطية تامة (بدون تسارع) — 4 اختبارات |
| `MoveResolver` | WASD → متجه تناظري | diagonal مش أسرع من المحوري |
| `TouchScheduler` | إجراءات → أحداث لمس بمواعيد | up بيفرّغ slot، السوايب مش بتتدمج |
| `FramePacer` | مواعيد ثابتة بدون drift | p99 jitter < 2ms في 600 إطار محاكاة |
| `LatencyBudget` | موديل الميزانية | `input_to_guest_us() < 10000` |

الـ `SensitivityModel` بيحسب `cm/360` لكل حالة — عشان اللاعب ينقل إحساسه من جهاز لجهاز (وده اللي بيخلي المحرر "يفهم" اللاعبين).

---

## 7) إدارة الموارد والذاكرة (لمتطلب 3 ساعات)

| المشكلة | الحل |
|---|---|
| نمو RSS في gfxstream (texture cache) | سقف حجم كاش + تفريغ دوري عند عدم استخدام اللعبة للـ textures (trim بعد 60s idle) |
| تكرار تخصيص/تحرير في الـ ring | ring ثابت الحجم (pre-allocated) — صفر تخصيص في المسار الساخن |
| تراكم QMP replies | قراءة غير متزامنة + سقف عمق الـ queue |
| تسريب handles | فحص دوري لعدد handles + log عند التجاوز |
| ذاكرة الـ guest | `-overcommit mem-lock=off` + balloon اختياري في وضع "تحت الضغط" |

القياس: خيط telemetry بياخد `GetProcessMemoryInfo` + `GetProcessHandleCount` كل 5 ثواني؛ تقرير soak بيقارن (0–5 دقائق) مع (170–180 دقيقة) — **الحد المسموح: +8% RSS** ولا انخفاض FPS > 5%.

---

## 8) الأمان والخصوصية

- **مفيش تليمتري افتراضي.** أي إرسال (تحديثات/تقارير كراش) محتاج موافقة صريحة، وبيتبعت بعد موافقة منفصلة لكل نوع.
- تقرير الكراش: stack trace + إصدار + نوع GPU + preset. **مفيش** أسماء مستخدمين/مسارات/بيانات لعب.
- الـ installer بيطلب UAC مرة واحدة **بس** لو محتاج تفعيل WHPX (اختياري)؛ التشغيل العادي بدون admin.
- مفيش خدمة/سيرفس دائمة، مفيش startup entry، مفيش درايفر خاص بينا (WHPX من مايكروسوفت).
- الـ 9p shared folder للقراءة/الكتابة — بيتم تحذير المستخدم إنه مجلد مشفّر ولا لأ.

---

## 9) أوضاع الفشل وكيف نتعامل معاها

| الحالة | السلوك |
|---|---|
| WHPX مش متاح | رسالة عربية بخطوات DISM + زر "نسخ الأمر" + خيار AEHD |
| snapshot فاسد/غير متوافق | إقلاع بارد تلقائي + إعادة بناء snapshot + إشعار |
| كراش QEMU | حفظ log، عرض "إعادة تشغيل سريع"، وحفظ حماية للـ userdata (read-only mount للتحقق) |
| درايفر GPU قديم | تحذير + تحويل تلقائي لـ D3D11 |
| ضغط ذاكرة | تخفيض preset تلقائي (بموافقة) + إغلاق كاش GPU |
| Anti-cheat رفض/حظر | مفيش أي محاولة تحايل — إظهار التحذير القانوني فقط |

---

## 10) ما الذي لم يُبنَ بعد في هذا الـ repo

للشفافية، الـ Prototype الحالي (C++) **لا يشمل**:

1. تشغيل QEMU فعليًا (الـ plan بيتولد، الـ spawn لسه على ويندوز فقط).
2. patch الـ QEMU (مخطط تفصيلي في `qemu-patch/`، كود مرجعي غير مبني).
3. صورة Android (محتاجة Linux build host — `docs/03-image-build.md`).
4. raw input/WASAPI على ويندوز (الكود موجود في `core/src/platform/windows/`, مش اتجمع هنا لأن مفيش ويندوز في بيئة العمل).
5. Qt UI قابل للتشغيل (ملفات QML كاملة + bridge، بس محتاجة Qt6 SDK).

الخطوة التالية: `docs/08-roadmap.md`.
