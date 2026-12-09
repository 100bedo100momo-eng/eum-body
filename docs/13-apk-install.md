# 13 — تسطيب APK من الواجهة (سحب وإفلات + adb)

> الهدف: المستخدم يسحب ملف `.apk` على نافذة EUM (أو يختار ملف) وخلاص يتسطّب جوه
> أندرويد — من غير ما يفتح CMD ولا يعرف حاجة عن adb.

---

## 1) إزاي بيشتغل

```
[اسحب .apk] → واجهة EUM → adb.exe → TCP 127.0.0.1:<adb_port> → QEMU hostfwd
                                              → guest 5555 (adbd) → pm install
```

* الـ UI بيشغّل `adb connect 127.0.0.1:<adb_port>` وبعدين
  `adb -s 127.0.0.1:<adb_port> install -r -t -g "<file>"`.
* `<adb_port>` = `40000 + instance_index*4 + 2` (كل instance ليه بورت لوحده،
  فمفيش تعارض لو شغّلت أكتر من VM).
* `-r` يستبدل نسخة موجودة ويحتفظ بالبيانات، `-t` يسمح بـ test APKs،
  `-g` يدّي صلاحيات الـ runtime على طول (مهم للعب من غير ما تلمس شاشة
  الصلاحيات بإيدك).
* بعد التسطيب بيتأكد من `pm list packages -3` مش بس كلام adb.

**مفيش أي حاجة سحرية:** لو adb رجّع `Failure [...]` بنعرض الكود وبنترجمه
لرسالة مفهومة. مفيش شريط تقدّم كدّاب.

---

## 2) المتطلبات

| المطلوب | إزاي |
|---|---|
| `adb.exe` | حط `platform-tools\adb.exe` جنب `eum_ui.exe` (أو جوه `platform-tools\`)، أو اضبط `EUM_ADB=<full path>` |
| adbd بيسمع على TCP | الـ image لازم يكون فيه `service.adb.tcp.port=5555` — مضبوط في `android/device/eum/props.mk` |
| VM شغالة | التسطيب بيحصل جوه جهاز شغال؛ لو مفيش VM هايطلع تنبيه |
| USB debugging | على images userdebug مقفول بالـ default على إنه مسموح؛ لو ظهر `unauthorized` اقبل التصريح جوه أندرويد |

`adb` مش جزء من الـ installer (رخصة platform-tools = Apache-2.0، بس حجمها
~10MB ومش محتاجة تكون معانا). لو مش موجود الواجهة بتقول المسار المتوقع
وبتدّي الحل بدل ما تفشل بصمت.

---

## 3) في الواجهة

صفحة **التطبيقات و APK** فيها:

* مربع كبير: **اسحب ملف هنا** أو زرار **اختار APK** (dialog مع فلتر `*.apk`).
* **تثبيت** (بيشتغل لما يكون فيه ملف + VM). السحب نفسه بيعتبر «تسطيب فورًا».
* **تحديث القائمة**: بيقرا `pm list packages -3` وبيطبعهم في الـ log.
* log حقيقي لآخر الأحداث + السطر اللي فيه مسار adb اللي اتختار.
* ملاحظة ثابتة تحت: ملفات ARM-only مرفوضة بالتصميم (قرار ج).

السحب والإفلات بيشتغل على النافذة كلها (`WM_DROPFILES` + `DragAcceptFiles`)،
ولو رميت أكتر من ملف بياخد أول `.apk` ويسيب الباقي.

---

## 4) من سطر الأوامر

```bash
eum apk install "C:\games\game.apk"          # وصل + سطّب
eum apk install game.apk --port 40002        # بورت instance معيّن
eum apk install game.apk --dry-run           # اطبع أوامر adb بدون تنفيذ
eum apk install game.apk --json              # نتيجة JSON للـ automation
eum apk list                                 # التطبيقات الخارجة المتسطّبة
eum apk connect                              # اختبار الوصول لـ adbd
```

أكواد الخروج: `0` نجاح، `2` استخدام غلط، `3` adb مش موجود، `4` مفيش جهاز،
`5` مدير الحزم رفض الـ APK.

---

## 5) أكواد الفشل اللي بنترجمها

| كود adb | اللي بيحصل | الرسالة |
|---|---|---|
| `INSTALL_FAILED_NO_MATCHING_ABIS` | APK فيه ARM بس | **قرار ج**: مفيش ترجمة ARM، فمش هيتسطّب |
| `INSTALL_FAILED_INSUFFICIENT_STORAGE` | مساحة الضيف خلصت | كبّر قرص البيانات |
| `INSTALL_FAILED_VERSION_DOWNGRADE` / `UPDATE_INCOMPATIBLE` | نسخة أقدم أو توقيع مختلف | اعمل uninstall الأول |
| `INSTALL_PARSE_FAILED_*` / `INVALID_APK` | ملف ناقص أو مش APK | نزّله تاني |
| `INSTALL_FAILED_OLDER_SDK` | محتاج أندرويد أحدث من API 30 | مفيش حل غير صورة أحدث |
| `INSTALL_FAILED_USER_RESTRICTED` | «تطبيقات مجهولة» مقفول | افتح الإعداد جوه أندرويد |
| `error: no devices` / `unauthorized` | adbd مش متاح أو مش مصرّح | اتأكد من `service.adb.tcp.port` واقبل التصريح |

---

## 6) اللي متحقق واللي لأ

| البند | الحالة |
|---|---|
| منطق الأوامر وقراءة الردود | ✅ **متغطي باختبارات** (`adb/*` في `core/tests`) |
| تشغيل adb حقيقي كـ subprocess | ✅ **متجرب** على لينكس بـ fake `adb` script (نفس كود التشغيل) |
| الـ UI (سحب/إفلات/أزرار/thread) | ✅ بيترجم لـ `eum_ui.exe` — ❌ **متحققش** على ويندوز هنا |
| التسطيب على جهاز أندرويد حقيقي | ❌ محتاج VM شغالة + `adb` + image فيها adbd على TCP |

الخطوة الأخيرة على أي جهاز فينا: شغّل الـ VM، اسحب APK، وشوف الـ log.
لو ظهر `no-device` فالمشكلة في الصورة (خاصية adbd) مش في البرنامج.
