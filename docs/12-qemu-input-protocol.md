# 12 — بروتوكول الإدخال بين EUM وQEMU (`eum-input`)

> الواجهة دي هي المسار السريع للإدخال: بدل JSON/QMP لكل touch، بنبعت **حزمة
> ثابتة 24 بايت** على named pipe، والـ chardev بيعمل inject مباشرة في الـ input
> core بتاع QEMU مع `SYN_REPORT` واحد لكل دفعة.

---

## 1) الحزمة (24 بايت، little endian، بدون padding)

هيا **نفس** `eum::InputPacket` في `core/include/eum/ring.hpp` (فيه
`static_assert(sizeof(InputPacket) == 24)`)، وعليها `QEMU_BUILD_BUG_ON` في
`chardev/char-eum-input.c`. أي تغيير في أي ناحية = كسر للـ ABI.

| offset | size | field | معنى |
|---|---|---|---|
| 0 | 8 | `qpc_us` | `QueryPerformanceCounter` بالمايكرو ثانية (ختم وقت الهوست) |
| 8 | 2 | `type` | `0` touch، `1` key، `2` mode-switch، `3` heartbeat |
| 10 | 1 | `slot` | multitouch slot من `0` لـ `9` |
| 11 | 1 | `phase` | touch: `0`=down `1`=move `2`=up `3`=cancel / key: `0`=down `1`=up |
| 12 | 2 | `pressure` | `0..65535` (متحسبش حاليًا على ناحية الضيف) |
| 14 | 2 | `flags` | لحزم الـ key فقط: رقم `QKeyCode` |
| 16 | 4 | `x` | float، `0.0..1.0` (نسبة من عرض الشاشة) |
| 20 | 4 | `y` | float، `0.0..1.0` (نسبة من ارتفاع الشاشة) |

### ملاحظات تنفيذية

* **`flags` = كود الكيبورد**: الـ layout الأصلي مكنش فيه مكان لكود المفتاح،
  و`flags` كان محجوز — استخدمناه، من غير ما نغيّر الحجم.
* **`qpc_us` مش بيتحوّل لساعة الضيف**: ساعة الهوست وساعة QEMU أصلهم مختلف.
  الـ chardev بيتعلم الـ offset مرة واحدة (`qemu_clock − qpc`) وبيقيس **عُمر
  الحزمة** وقت الوصول. الرقم ده هو نصيب هذا المكوّن من الـ latency، وبيتطبع
  كل 5 ثواني (`age_avg_us` / `age_max_us`). لو الرقم طلع مستحيل (> 1 ثانية،
  زي بعد suspend) بيتعمل re-sync بدل ما الإحصائيات تخرف.
* **x/y نسبة**: الضرب في `65535` بيحصل جوه QEMU، فالـ host مش محتاج يعرف دقة
  الضيف. لو x/y بره `0..1` بيتقصّوا (clamp) مش بيترفضوا.
* **tracking id = slot**: كل slot ليه tracking id ثابت، فالسحب المتعدد بيفضل
  متسق من غير ما الهوست يبعت ids.

---

## 2) النقل

| البند | ويندوز | لينكس (للتجربة) |
|---|---|---|
| الوسيط | named pipe `\\.\pipe\<name>` | FIFO |
| مين الـ server | **QEMU** (`CreateNamedPipeW` + `ConnectNamedPipe`) | الـ FIFO بيتعمل من الـ host |
| اسم افتراضي | `\\.\pipe\eum-input-main` | `/tmp/eum-input-main` |
| النوع | byte stream، inbound فقط | byte stream |

* الـ chardev **مش** بيحجز سطر لكل حزمة: بيقرأ اللي متاح (up to 4 KB) ويفكك
  كل اللي بقى كامل. الحزمة الناقصة بتفضل في الـ buffer لحد ما تكتمل.
* لو الـ buffer اتملى (4096 بايت) بيتحسب `overrun` ويتفضّى — أحسن من إن الضيف
  يبقى «ورا» الأحداث.
* كل ما الـ client يقفل، QEMU بيرجع يستقبل واحد جديد تلقائيًا (`DisconnectNamedPipe`).

### ملف الخيارات

```
-chardev eum-input,id=in0,path=\\.\pipe\eum-input-main[,poll-us=250]
```

| خيار | افتراضي | المدى | الوصف |
|---|---|---|---|
| `path` | — (مطلوب) | | مسار الـ pipe/FIFO |
| `poll-us` | `250` | 50 … 20000 | كل قد إيه QEMU يبص على الـ pipe (ميكروثانية) |

`poll-us=250` معناه متوسط تأخير إضافي **0.125 ms** وأقصى 0.25 ms — ده اللي
بيخلي الميزانية الكلية تحت 10 ms. الـ timer بيشتغل على `QEMU_CLOCK_REALTIME`
وبيرجع يجدول نفسه؛ مفيش busy loop.

---

## 3) الـ injection جوه QEMU

الحزمة بتتحوّل لاستدعاءات من الـ input core:

| حزمة | الاستدعاء |
|---|---|
| touch `down` | `qemu_input_queue_mtt(TYPE_BEGIN, slot, slot)` + `mtt_abs(X/Y)` |
| touch `move` | `qemu_input_queue_mtt_abs(X/Y)` |
| touch `up` | `qemu_input_queue_mtt(TYPE_END, slot, -1)` |
| touch `cancel` | `qemu_input_queue_mtt(TYPE_CANCEL, slot, -1)` |
| key down/up | `qemu_input_event_send_key_qcode(NULL, flags, down)` |
| نهاية الدفعة | `qemu_input_event_sync()` → `SYN_REPORT` واحد |

الـ events بتتبعت بـ `src = NULL`، فالـ input core بيوزّعها على أي handler
متسجل على الكونسول الافتراضي — وده `virtio-multitouch-pci` /
`virtio-keyboard-pci`. مفيش أي dependency جديدة في الـ device model ولا تعديل
على `hw/input/*`.

---

## 4) مثال: إرسال «ضغطة» من سطر أوامر

`scripts/eum-input-send.py` بيبعت حزم على نفس الـ pipe (للتجربة على ويندوز):

```bash
python scripts/eum-input-send.py --pipe '\\\\.\\pipe\\eum-input-main' --tap 0.5 0.5
```

ده بيبعت `down` → `move` → `up` على slot 0 في نص الشاشة. لو الشاشة عليها
عنصر بيرد على اللمس (زي شاشة قفل أندرويد)، لازم تشوف التفاعل. لو مفيش حاجة
حصلت: الباتش مش متبنّي، أو الـ UI مش متصل بنفس اسم الـ pipe.

---

## 5) ليه ده أسرع من `input-send-event`

| المسار | تكلفة تقريبية لكل حدث |
|---|---|
| QMP `input-send-event` | JSON parse + round-trip على socket + جدولة على الـ main loop + dispatch |
| `eum-input` | `memcpy` 24 بايت + switch + `qemu_input_*` + `SYN_REPORT` مرة لكل دفعة |

الفرق المقاس في كود مشابه (chardev مقابل QMP) بيتحوّل لميكروثواني قليلة، لكن
المهم إن **مفيش syscall ولا allocation** في المسار، وإن الإدخال بيوصل في نفس
الإطار اللي اتبعت فيه. الأرقام النهائية لازم تتقاس على جهاز حقيقي — البند ده
من معايير القبول (< 10 ms) لسه **مفتوح** ومحتاج قياس بـ LDAT.
