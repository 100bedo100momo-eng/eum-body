# 11 — بناء QEMU fork (EUM)

> الصفحة دي بتوصّف **بناء فعلي** للـ fork: QEMU 8.2.0 upstream + باتشتين من عندنا.
> الباتشات **متأكد إنها بتتركب** على 8.2.0 الأصلي ومتحقَّق منها آليًا
> (`scripts/verify-qemu-patches.sh`). **الترجمة نفسها لسه ما اتعملتش** في بيئة
> التطوير (مفيش glib ولا meson ولا ويندوز) — الخطوة دي محتاجة الآلة اللي في القسم 2.

---

## 1) اللي متحقق واللي لأ (بصراحة)

| البند | الحالة | إزاي اتأكدنا |
|---|---|---|
| الباتشات بتتركب على `v8.2.0` | ✅ متحقق | `git apply --check --whitespace=error-all` على tarball أصلي |
| `qapi/char.json` و`qapi/audio.json` سليمة | ✅ متحقق | اتحلّلت بـ `scripts/qapi/parser.py` بتاع QEMU نفسه |
| تسجيل الـ backend في الـ type system | ✅ في الكود | `type_init()` + `TYPE_CHARDEV_EUM_INPUT` + `chardev/meson.build` |
| الترجمة بتنجح | ❌ **متحققتش** | محتاجة glib-2.0 + meson + ninja (ويندوز/MSYS2 أو لينكس) |
| الصوت بيشتغل على جهاز حقيقي | ❌ **متحققش** | محتاج تشغيل على ويندوز بجهاز صوت |
| قياس latency فعلية | ❌ **متحققش** | محتاج الجهاز + لعبة/اختبار touches |

**يعني إيه ده للمنتج؟** الـ UI بيدوّر على `.\qemu\qemu-system-x86_64.exe`؛ لغاية ما
الملف ده يتولد من السكربت اللي تحت، الـ UI هيقول "QEMU مش موجود" (وده السلوك
المقصود، مش خطأ صامت).

---

## 2) المتطلبات

### المسار الموصى به: ويندوز 10/11 + MSYS2

```powershell
# في PowerShell (مرة واحدة)
winget install --id MSYS2.MSYS2 -e
```

بعد كده من **MSYS2 MINGW64 shell** (مش cmd ولا PowerShell):

```bash
pacman -Syu
pacman -S --needed git mingw-w64-x86_64-toolchain mingw-w64-x86_64-glib2 \
    mingw-w64-x86_64-pixman mingw-w64-x86_64-ninja mingw-w64-x86_64-meson \
    mingw-w64-x86_64-pkg-config mingw-w64-x86_64-python mingw-w64-x86_64-zlib
```

### المسار التاني: لينكس cross-compile

أصعب بكتير لأن glib/pixman بتوع win32 مش متوفرة في المستودعات عادة:

```bash
sudo apt install -y build-essential ninja-build pkg-config mingw-w64 \
    libglib2.0-dev libpixman-1-dev python3-venv
# ولازم glib+pixman مبنيين للـ target (mingw) — أسهل طريقة: MXE
#   https://mxe.cc  →  make MXE_TARGETS=x86_64-w64-mingw32.static glib pixman
```

غير كده استخدم `--cross` في السكربت مع `PKG_CONFIG_PATH` بيشاور على نسخ win32.

---

## 3) البناء

```bash
# من جذر المستودع
./scripts/build-qemu-fork.sh
```

السكربت بيعمل بالترتيب:

1. ينزّل `qemu-8.2.0` في `build/qemu-8.2.0/` لو مش موجود.
2. يطبّق `qemu-patch/0001-*` و`0002-*` (وبيتخطى لو مطبّقة قبل كده).
3. يتأكد من glib/pixman/ninja/meson.
4. `configure --target-list=x86_64-softmmu --enable-wasapi --enable-whpx …`.
5. `ninja`
6. ينسخ `qemu-system-x86_64.exe` + الـ DLLs المطلوبة إلى `./qemu/`.
7. يتأكد إن `-chardev help` فيه `eum-input` و`-audiodev help` فيه `wasapi`.

مخرجات متوقعة:

```
qemu/
├── qemu-system-x86_64.exe      # ~40–60 MB مع الـ DLLs
├── libglib-2.0-0.dll
├── libpixman-1-0.dll
├── libintl-8.dll, libiconv-2.dll, zlib1.dll, libgcc_s_seh-1.dll …
```

`./qemu/` هي اللي الـ UI بيدوّر عليها (نفس الفولدر اللي الـ installer بيحط فيه).

### إعادة البناء بعد تعديل باتش

```bash
RECONFIGURE=1 ./scripts/build-qemu-fork.sh
```

---

## 4) التحقق بدون ترجمة (سريع، يشتغل في أي مكان)

```bash
./scripts/verify-qemu-patches.sh
```

بينزّل 36 MB tarball، ويطبّق الباتشات، وبيتحقق من الـ qapi، وبيطلع `PASS`.
ده الاختبار اللي بيتشغّل في CI واللي بيضمن إن الباتش لسه مطابق للـ upstream.

---

## 5) التشغيل اليدوي (بدون UI) لاختبار الباتشات

```bat
qemu\qemu-system-x86_64.exe ^
  -accel whpx -m 2048 -smp 2 -machine q35 ^
  -chardev eum-input,id=in0,path=\\.\pipe\eum-input-main,poll-us=250 ^
  -device virtio-multitouch-pci -device virtio-keyboard-pci ^
  -audiodev wasapi,id=snd,buffer-ms=10 ^
  -device intel-hda -device hda-duplex,audiodev=snd ^
  -drive file=system.qcow2,if=virtio,format=qcow2
```

* الـ `chardev` هو **server**: بيعمل named pipe وبيستنى العميل (EUM) يتصل.
* لو `eum-input` مش معروف: الباتش 0001 مش متطبّق أو مش متبنّي.
* لو `-audiodev wasapi` رفض: الباتش 0002 مش متبنّي → استخدم `-audiodev dsound`.
* بروتوكول الحزم وترتيب الـ touches: `docs/12-qemu-input-protocol.md`.

---

## 6) الترخيص — مهم قبل التوزيع

QEMU تحت **GPL-2.0-or-later**. لما توزّع `qemu-system-x86_64.exe` معدّل:

* لازم توفّر **الكود المصدري** للمعدّل (الـ tarball + الباتشات كفاية، بس لازم يكون
  متاح فعليًا للمستخدم — لينك + نسخة في الـ release).
* ما ينفعش تربط الـ fork بكود مغلق بطريقة تخالف GPL. الـ UI بتاعنا بيتكلم مع QEMU
  عبر **QMP/named pipe** = security boundary، مش linkage — وده التصميم المقصود.
* الـ `THIRD_PARTY_LICENSES.md` فيه نص GPLv2 وLGPLv2.1 بالفعل؛ حدّثه لو ضفت DLLs جديدة
  (glib → LGPL، pixman → MIT، zlib → zlib، libiconv → LGPL).

---

## 7) مشاكل معروفة

| العرض | السبب | الحل |
|---|---|---|
| `ERROR: glib-2.0 not found` | glib مش متثبتة للـ target | `pacman -S mingw-w64-x86_64-glib2` أو MXE |
| `configure: error: unknown option --enable-wasapi` | الباتش 0002 مش متطبّق | شغّل السكربت من جديد (بيتحقق قبل ما يطبّق) |
| الـ exe بيفتح ويقفل فورًا من الـ UI | DLL ناقصة | شغّل الـ exe من `qemu/` في نفس الفولدر؛ شوف `ldd` |
| `eum-input: cannot create pipe` | pipe بنفس الاسم مفتوح من instance تاني | كل instance تاخد اسم مختلف: `path=\\.\pipe\eum-input-<n>` |
| الإدخال بيوصل متأخر | `poll-us` كبير أو الـ host مش بيكتب flush | خلي `poll-us=250` وخلي الهوست يكتب حزمة كاملة مرة واحدة |
