# باتشات QEMU fork — EUM

> **الحالة الحقيقية:** الباتشتين **مكتوبين كـ patch فعلي** وبيركّبوا على QEMU
> **v8.2.0** الأصلي من غير أي fuzz (`git apply --check --whitespace=error-all`)،
> والـ qapi اتحقق منه ببارسر QEMU نفسه. **الترجمة نفسها لسه ما اتعملتش** —
> مفيش glib ولا meson ولا ويندوز في بيئة التطوير. خطوة الترجمة في
> `docs/11-qemu-fork-build.md` والملف `scripts/build-qemu-fork.sh`.

```
qemu-patch/
├── 0001-chardev-add-eum-input-low-latency-backend.patch   (4 ملفات، +710 سطر)
└── 0002-audio-add-wasapi-backend.patch                    (5 ملفات، +810 سطر)
```

## التحقق (شغّلها في أي وقت)

```bash
./scripts/verify-qemu-patches.sh
```

بينزّل `v8.2.0` (36 MB)، يطبّق الباتشات، يحلل الـ qapi، ويتأكد إن الـ C سليم
هيكليًا. النتيجة في آخر تشغيل:

```
== applied 0001-chardev-add-eum-input-low-latency-backend.patch
== applied 0002-audio-add-wasapi-backend.patch
qapi ok: chardev eum-input + audiodev wasapi present
ok: chardev/char-eum-input.c 677 lines
ok: audio/wasapiaudio.c 675 lines
== PASS: patches apply to QEMU v8.2.0 and the schemas parse
```

---

## Patch 0001 — `eum-input` chardev

**المشكلة:** الطريقة العادية لحقن الإدخال هي QMP `input-send-event`: كل حدث
JSON على socket + round-trip + جدولة على الـ main loop. على لعبة لمس 1280×720
ده بيضيف 1–3 ms ومعه allocator churn.

**الحل:** chardev جديد بيقرأ حزم **24 بايت** من named pipe (ويندوز) أو FIFO
(لينكس للتجربة) ويحقنها مباشرة في الـ input core من timer بتردد عالي، مع
`SYN_REPORT` واحد لكل دفعة.

| الملف | التغيير |
|---|---|
| `qapi/char.json` | عضو `eum-input` في `ChardevBackendKind` + `ChardevEumInput` (`path`, `poll-us`) + wrapper + member في union |
| `include/chardev/char.h` | `#define TYPE_CHARDEV_EUM_INPUT "chardev-eum-input"` |
| `chardev/char-eum-input.c` | backend كامل: winsock-free overlapped pipe (server)، POSIX FIFO، decode، inject، إحصائيات latency |
| `chardev/meson.build` | إضافة الملف لـ `chardev_ss` |

**ليه من غير أي تعديل على `hw/input/*`:** الأحداث بتتبعت بـ `src = NULL`،
والـ input core بيوزعها على أي handler متسجل بدون console — وده
`virtio-multitouch-pci` / `virtio-keyboard-pci` نفسه (نفس مسار
`qmp_input_send_event`). يعني صفر تغيير في device model = باتش أصغر وأقل عرضة
للكسر مع أي تحديث upstream.

**الحزمة:** هي نفس `eum::InputPacket` في `core/include/eum/ring.hpp`. التفاصيل
الكاملة + جدول الحقول في `docs/12-qemu-input-protocol.md`، ومثبتة باختبار في
`core/tests/test_main.cpp` (`input-packet/abi-offsets`).

**الاستخدام:**

```
-chardev eum-input,id=in0,path=\\.\pipe\eum-input-main,poll-us=250
-device virtio-multitouch-pci -device virtio-keyboard-pci
```

**إحصائيات:** كل 5 ثواني على stderr:

```
[eum-input] pkts=3002 touch=2998 keys=4 drops=0 overruns=0 age_avg_us=180 age_max_us=410
```

`age_*_us` = قد إيه الحزمة كانت قديمة وهي بتتحقن (نصيب الـ chardev من ميزانية
الـ 10 ms). بيتحسب بمقارنة ختم وقت الهوست بساعة QEMU مع offset بيتعلم نفسه،
وبيعمل re-sync لو الرقم مستحيل (بعد suspend مثلًا).

---

## Patch 0002 — `audiodev wasapi`

**المشكلة:** QEMU 8.2 على ويندوز عنده DirectSound بس، وDirectSound في الحقيقة
طبقة إضافية فوق WASAPI بتبفّر latency ومحتاجة CPU أكتر.

**الحل:** backend أصلي لـ WASAPI:

* `IMMDeviceEnumerator` → الجهاز الافتراضي (render/capture).
* shared mode event-driven افتراضيًا، وexclusive mode عبر
  `-audiodev wasapi,id=snd,exclusive=on` (latency أقل، الجهاز بيتحجز).
* `get_buffer_out`/`put_buffer_out` مباشرة على `IAudioRenderClient` = نسخة
  واحدة، بدون ring وسيط وبدون polling.
* capture كامل عبر `IAudioCaptureClient` (مايك للشات الصوتي).

| الملف | التغيير |
|---|---|
| `qapi/audio.json` | `wasapi` في `AudiodevDriver` + `AudiodevWasapiOptions` (`in`, `out`, `exclusive`, `buffer-ms`) + member في union |
| `audio/wasapiaudio.c` | backend كامل (playback + capture) |
| `audio/meson.build` | إضافة الملف |
| `meson.build` | اكتشاف `mmdeviceapi.h`/`audioclient.h` + `CONFIG_AUDIO_WASAPI` + `wasapi` قبل `dsound` في ترتيب الافتراضي |
| `meson_options.txt` | `-Dwasapi=auto|enabled|disabled` |

**الاستخدام:**

```
-audiodev wasapi,id=snd,buffer-ms=10[,exclusive=on]
-device intel-hda -device hda-duplex,audiodev=snd
```

`buffer-ms` بين 3 و500 (افتراضي 20). أقل من 10 عمليًا محتاج `exclusive=on`.

---

## Patch 3 (مؤجل) — gfxstream / snapshot

الباتشات الخاصة بـ `virtio-gpu-gfxstream.c` (frame queue depth) وسلامة snapshot
بتاع GPU **مش في المستودع ده** لأنها بتخص fork بتاع Android Emulator (مش
upstream 8.2.0) والكود مش متاح هنا للتحقق منه. مذكورة في
`docs/08-roadmap.md` كخطوة لاحقة، ومش هنكتب باتش لعربية كود مش شايفينها.

---

## بناء وتشغيل

1. `./scripts/build-qemu-fork.sh` (ويندوز + MSYS2 هو المسار الموصى به).
2. الـ exe بيتنسخ في `./qemu/` — نفس المكان اللي الـ UI بيدوّر فيه.
3. اختبار الإدخال بدون الـ UI:
   `python scripts/eum-input-send.py --pipe '\\.\pipe\eum-input-main' --tap 0.5 0.5`

الترخيص: QEMU **GPL-2.0-or-later**. أي توزيع للـ exe المعدّل لازم يوفّر
الكود المصدري (tarball + الباتشات). التفاصيل في `docs/11-qemu-fork-build.md`
قسم 6 و`THIRD_PARTY_LICENSES.md`.
