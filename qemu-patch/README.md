# patches الـ QEMU fork

> **الحالة:** تصميم + كود مرجعي. **مش مبني ولا متجرب** في هذه البيئة (مفيش ويندوز ولا نسخة QEMU هنا).
> الهدف من الملف ده إن المهندس اللي هيبدأ المرحلة 3 يعرف بالظبط إيه اللي يتعمل، وفين، وبكام سطر.

نستهدف نسخة الـ **Android Emulator QEMU fork** (مش upstream) لأن gfxstream وquick-boot موجودين فيها.

---

## Patch 1 — `eum-input` chardev + virtio-multitouch glue (أهم patch)

**المشكلة:** `-device virtio-multitouch-pci` بياخد أحداث من `QemuInputHandlerState` اللي بتغذيها أحداث نافذة QEMU نفسها. احنا عايزين نغذّيها من **shared-memory ring** بدون JSON وبدون socket.

**الحل:** chardev جديد بيقرأ `InputPacket` (24 بايت) ويعمل inject مباشرة.

| الملف | التغيير | سطور تقديرية |
|---|---|---|
| `chardev/char-eum-input.c` | chardev backend: `open()` بيفتح الـ pipe، `chr_eum_input_read()` بيقرأ حزم 24B، `can_read` دايمًا true | ~180 |
| `chardev/meson.build` + `chardev/char.c` | تسجيل `TYPE_CHARDEV_EUM_INPUT` | ~10 |
| `hw/input/virtio-input-hid.c` | `virtio_multitouch` ياخد `chardev` property ويستدعي `qemu_input_event_send` بالـ slot/coords | ~120 |
| `include/hw/input/virtio-input.h` | إضافة `CharBackend chr` | ~5 |

**تفاصيل مهمة:**
- الحزمة فيها `qpc_us`؛ نحوّله لـ guest clock عبر `qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)` ونحطه في `QemuInputEvent` timestamp — من غيره الـ guest هيعتبر الأحداث "الآن" وده بيخرّب الـ latency measurement.
- `type=2` (تبديل وضع) بيتبعت كـ `Q_KEY_CODE_F8` مخصص للـ guest agent (اختياري).
- لو الـ ring فاضي: `qemu_chr_be_can_write` بترجع 0 → QEMU بينام على `qemu_chr_be_event(CHR_EVENT_OUT)`، مفيش busy loop.
- **قاعدة صارمة:** مفيش أي alloc على المسار ده. buffers pre-allocated.

**كود مرجعي:** `eum-input-chardev.c` في نفس المجلد (هيكل + منطق، مش patch كامل).

---

## Patch 2 — `audiodev wasapi`

| الملف | التغيير | سطور |
|---|---|---|
| `audio/wasapiaudio.c` | backend جديد بنفس واجهة `audio/audio_template.h` | ~380 |
| `audio/meson.build`, `qapi/audio.json` | تسجيل `AudioBackend wasapi` + `exclusive`, `buffer-ms` | ~20 |
| meson: ربط `ole32`, `uuid`, `avrt` | — | ~5 |

السلوك: `wasapi_init_out()` بيعمل IAudioClient3 بفترة 10ms، `wasapi_write()` بيسحب من الـ mixeng buffer، `wasapi_get_avail()` مربوطة بعدد الفريمات المستهلكة (الـ audio clock).
الكود المرجعي موجود في `core/src/platform/windows/audio_win.cpp` (نفس المنطق على مستوى Win32).

---

## Patch 3 — GPU frame queue depth + snapshot fixes

| الملف | التغيير |
|---|---|
| `hw/display/virtio-gpu-gfxstream.c` (في الـ fork) | تعريض property `frame-queue-depth` (افتراضي 1) لتقليل latency على حساب throughput |
| `migration/savevm.c` / gfxstream snapshot | التأكد إن GPU state داخل الـ snapshot، وإرجاع خطأ واضح لو فشل (بدل snapshot فاسد صامت) |

---

## كيف نبني الـ fork

```bash
# على لينكس (cross-compile صعب؛ الأسهل: build على ويندوز بـ MSYS2 أو CI ويندوز)
git clone https://android.googlesource.com/platform/external/qemu
cd qemu && git checkout <tag المطابق للـ emulator version>
git apply ../qemu-patch/0001-eum-input.patch
./android-configure.sh --disable-ui --enable-gfxstream
make -j$(nproc)
```

**التزام GPLv2:** الـ patches دي ونسخة الـ source الكاملة لازم تتاح مع أي binary بنوزّعه (راجع `docs/06`).

---

## معايير قبول الـ patch

1. `-chardev eum-input,id=in0,path=...` + `-device virtio-multitouch-pci,chardev=in0` يشتغلوا بدون crash.
2. لمسة واحدة تظهر في الـ guest خلال ≤ 1ms (قياس بـ `EumInputProbe` APK).
3. 10 إصبع في نفس الوقت (slot 0..9) بدون تداخل.
4. صفر alloc في `chr_eum_input_read` (يتأكد بـ ETW heap allocation profiling).
5. `checkpatch.pl` نضيف + مفيش warnings.
