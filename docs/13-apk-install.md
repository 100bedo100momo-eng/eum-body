# 13 — تسطيب APK: ملف واحد، أو حزمة Split كاملة، بشريط تقدّم حقيقي

> الهدف: المستخدم يسحب ملف `.apk` (أو حزمة `base.apk` + `split_config.*.apk`) على
> نافذة EUM وخلاص يتسطّب جوه أندرويد — من غير CMD، ومن غير ما يشوف «63%» وهمية.
> كل نسبة في الشريط بتتقاس بعدد بايتات اتسلّمت فعلًا لـ adb.

---

## 1) إزاي بيشتغل

```
[اسحب APK / حزمة] → واجهة EUM → adb.exe → TCP 127.0.0.1:<adb_port> → QEMU hostfwd
                                    │            → guest 5555 (adbd)
                                    └─ pm install-create -S <total>
                                       pm install-write -S <size> <session> <name> -   ← البايتات من stdin
                                       pm install-commit <session>
```

* التسطيب بيتم في **جلسة واحدة** (`install-create` → `install-write` × N →
  `install-commit`). دي نفس المعاملة اللي bundletool بيعملها، وAndroid بيرفض
  التسطيب من غيرها لو الـ APK جاي من App Bundle.
* كل جزء بيتدفع عبر **stdin** لأمر `pm install-write` (بـ `adb exec-in`، مش
  `adb shell`: الـ shell بيترجم CR/LF على بعض نسخ ويندوز وده يخرّب الملف).
  احنا اللي بنكتب البايتات، فبنعرف بالظبط كام بايت اتسلّم → الشريط حقيقي.
* `<adb_port>` = `40000 + instance_index*4 + 2` (كل instance ليه بورت لوحده).
* `-r` يستبدل نسخة موجودة ويحتفظ بالبيانات، `-t` يسمح بـ test APKs،
  `-g` يدّي صلاحيات الـ runtime على طول.
* بعد التسطيب بيتأكد من `pm list packages -3` مش بس كلام adb.

**مفيش أي حاجة سحرية:** لو `pm` رجّع `Failure [...]` بنعرض الكود وبنترجمه
لرسالة مفهومة، والـ log بيوريك نص adb الخام.

---

## 2) الحزم (Split APKs)

أي تطبيق من App Bundle بييجي كذا ملف:

```
base.apk                     ← الكود والمانيفست (لازم)
split_config.x86_64.apk      ← مكتبات x86_64  ✅ بيتسطّب
split_config.arm64_v8a.apk   ← مكتبات ARM      ⛔ بيتخطى (قرار ج)
split_config.xxhdpi.apk      ← موارد الشاشة    ✅
split_config.en.apk          ← موارد اللغة     ✅
split_feature_levels.apk     ← ميزة (Feature)  ✅
```

* الفلترة بتحصل **قبل** ما نرفع حاجة: `adb::classify_split()` بتقرا اسم الملف،
  و`SplitSet::resolve()` بيختار كل حاجة إلا أجزاء ARM.
* جزء ARM على جهاز x86_64 كان هيفشّل التسطيب كله بـ
  `INSTALL_FAILED_NO_MATCHING_ABIS`؛ دلوقتي بيتخطى ومعروض في الواجهة
  («Skipped ARM splits») وفي الـ CLI (`[skip] ...`).
* لازم `base.apk` واحد بالظبط في المجموعة، وإلا بنرفض قبل أي أمر adb.

---

## 3) في الواجهة

صفحة **التطبيقات و APK** فيها:

* مربع كبير: **اسحب ملف هنا** أو زرار **اختار APK** — الـ dialog بيسمح
  **باختيار متعدد** (Ctrl/Shift) عشان تختار base + splits مع بعض.
* **تثبيت** (بيشتغل لما يكون فيه ملفات + VM). السحب نفسه بيعتبر «تسطيب فورًا»،
  ولو رميت مجموعة ملفات مرة واحدة بيتسطّبوا في جلسة واحدة.
* **شريط تقدّم حقيقي**: النسبة = بايتات اتكتبت في stdin ÷ إجمالي الحجم المختار،
  وتحته `1.2 MiB / 2.6 MiB · pushing base.apk`. الشريط بيقف عند 100% بس لما
  `install-commit` يرجع `Success`.
* **تحديث القائمة**: بيقرا `pm list packages -3` وبيطبعهم في الـ log.
* log حقيقي لآخر الأحداث + السطر اللي فيه مسار adb اللي اتختار.
* ملاحظة ثابتة تحت: ملفات ARM-only مرفوضة بالتصميم (قرار ج).

---

## 4) من سطر الأوامر

```bash
eum apk install "C:\games\game.apk"                 # ملف واحد
eum apk install base.apk split_config.x86_64.apk    # حزمة بأجزائها
eum apk install --dir "C:\dumps\mygame"             # كل *.apk في المجلد
eum apk install --dir C:\dumps\mygame --dry-run     # اطبع أوامر pm بدون تنفيذ
eum apk install game.apk --port 40002 --json        # instance معيّن + JSON
eum apk list                                        # التطبيقات المتسطّبة
eum apk connect                                     # اختبار الوصول لـ adbd
```

الشريط في الـ CLI بيتطبع على نفس السطر (بـ `\r`) لو الطرفية TTY، وكل 10% لو
المخرجات متحوّلة لملف.

أكواد الخروج: `0` نجاح، `2` استخدام غلط/مجموعة غير صالحة، `3` adb مش موجود،
`4` مفيش جهاز، `5` مدير الحزم رفض.

---

## 5) المتطلبات

| المطلوب | إزاي |
|---|---|
| `adb.exe` | حط `platform-tools\adb.exe` جنب `eum_ui.exe` (أو جوه `platform-tools\`)، أو اضبط `EUM_ADB=<full path>` |
| adbd بيسمع على TCP | الـ image لازم يكون فيه `service.adb.tcp.port=5555` — مضبوط في `android/device/eum/props.mk` |
| VM شغالة | التسطيب بيحصل جوه جهاز شغال؛ لو مفيش VM هايطلع تنبيه |
| `adb exec-in` | نسخة platform-tools حديثة (30+، 2020). لو الـ adb قديم جدًا التسطيب هيفشل بخطأ واضح |

---

## 6) أكواد الفشل اللي بنترجمها

| كود adb | اللي بيحصل | الرسالة |
|---|---|---|
| `INSTALL_FAILED_NO_MATCHING_ABIS` | APK فيه ARM بس | **قرار ج**: مفيش ترجمة ARM، فمش هيتسطّب |
| `INSTALL_FAILED_INSUFFICIENT_STORAGE` | مساحة الضيف خلصت | كبّر قرص البيانات |
| `INSTALL_FAILED_VERSION_DOWNGRADE` | النسخة أقدم من المتسطّبة | شيل القديم الأول أو حط APK أحدث |
| `INSTALL_FAILED_INVALID_APK` | الملف تالف/مش APK | الملف ناقص تحميل |
| `INSTALL_FAILED_USER_RESTRICTED` | التسطيب مقفول من الضيف | فعّل «التسطيب من مصادر غير معروفة» |
| `INSTALL_FAILED_TEST_ONLY` | APK معمول debug | بيتخطى بـ `-t` (بنستخدمها دايمًا) |
| `INSTALL_FAILED_OLDER_SDK` | APK لنسخة أندرويد أحدث | محتاج صورة أحدث من Android 11 |
| `unauthorized` | الضيف لسه ما وافقش على التصريح | اقبل الـ debugging جوه أندرويد |
| `no device` | adbd مش سامع | الـ image من غير `service.adb.tcp.port`، أو VM لسه بتقلع |

جدول الترجمة نفسه في الكود: `core/src/adb.cpp` (`failure_from_code`)، ومتغطي
باختبارات في `core/tests/test_main.cpp`.
