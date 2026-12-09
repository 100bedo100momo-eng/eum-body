# 14 — Quick Boot عبر QMP: savevm عند الخروج، واستئناف مقيس تحت 10 ثواني

> الفكرة: لما تقفل الـ VM، EUM بيوقفها مؤقتًا ويكتب حالة الجهاز كاملة (RAM +
> حالة الأقراص) كـ snapshot جوّا نفس ملف الـ overlay. لما تشغّلها تاني، EUM
> بيرجّع الحالة دي في ثواني بدل إقلاع أندرويد كامل (25–40 ثانية).
>
> **الرقم اللي بتشوفه رقم مقيس** — بنقيس زمن `stop → loadvm → cont` بنفسنا
> وبنقوله، ومش بنفترض إنه «سريع».

---

## 1) الحلقة الكاملة

```
الخروج:
  QMP connect → stop → savevm quickboot → cont → (اكتب metadata لو نجح)
البدء:
  QMP connect → info snapshots → [موجود؟] → stop → loadvm quickboot → cont
                                                └─ قياس الزمن → تقرير
```

* أوامر QMP: `stop` / `cont` (QMP أصلي)، و`savevm` / `loadvm` /
  `info snapshots` / `delvm` عبر `human-monitor-command` (HMP).
* أي رد فيه `Error` / `does not support snapshots` / `No block device` بيتعامل
  كفشل (`quickboot::hmp_looks_failed`)، مش كنجاح صامت.
* لو `savevm` فشل، الـ VM **بترجع تكمل** على طول (`cont` في كل المسارات) —
  ممنوع نسيب جهاز متجمّد.
* الـ snapshot نفسه جوّا الـ qcow2 overlay (`instances\<name>.0.qcow2`)، مش ملف
  منفصل، فمفيش نسخ 2GB كل خروج.

---

## 2) إمتى بنحفظ وإمتى لأ

| الحالة | السلوك |
|---|---|
| جلسة أقل من 30 ثانية | **مفيش snapshot** (`TooShort`): الضيف ما كانش خلّص إقلاع، والاستئناف هيبقى أسوأ من الإقلاع البارد |
| Quick Boot مقفول من الإعدادات | مفيش snapshot ولا استئناف |
| إعداد اتغيّر (أنوية/ذاكرة/GPU/دقة/صوت) | `config_hash` اتغيّر → الـ metadata بتبقى «مش مطابقة» → إقلاع بارد مرة واحدة، وبعدها snapshot جديد |
| `savevm` رجّع خطأ | الـ VM بتكمل عادي، والرسالة بتقول إن الـ snapshot فشل، والـ metadata القديمة ما بتتغيّرش |
| snapshot مش موجود وقت البدء (اتمسح/الـ overlay جديد) | الـ QMP probe مش هيلاقي الـ tag → الضيف بيكمّل إقلاع بارد. **مش** بنستخدم `-loadvm` على سطر الأوامر عشان snapshot ناقص ما يمنعش الـ V من إنها تقلع |

---

## 3) ليه من غير `-loadvm` على سطر الأوامر

`-loadvm quickboot` في QEMU معناها: لو الـ snapshot مش موجود، **QEMU يخرج بخطأ**
ولا يقلعش. ده بيحوّل metadata قديمة لجهاز «مش راضي يشتغل».

بدلها EUM بيعمل الاستئناف بعد التشغيل عبر QMP:

1. بيتأكد بـ `info snapshots` إن الـ tag موجود فعلًا.
2. `stop` → `loadvm quickboot` → `cont`.
3. بيقيس الزمن بين (2) و(3) ويعرضه.

يعني أسوأ حالة = إقلاع بارد، مش فشل تشغيل. والزمن ده هو اللي بيتقارن بميزانية
10 ثواني (`Policy::resume_budget_ms`).

---

## 4) الاستخدام من الـ CLI

```bash
# الـ qmp_port = 40000 + instance_index*4  (instance 0 = 40000)
eum quickboot save   --port 40000 --session-ms 90000        # حفظ يدوي
eum quickboot status --port 40000                           # الـ snapshots الموجودة
eum quickboot drop   --port 40000                           # مسح الـ snapshot
eum quickboot status --port 40000 --json                    # للـ automation
```

* `--session-ms` إجباري في `save`: هو طول الجلسة، والكود هو اللي بيقرر لو
  الجلسة طويلة كفاية (مش انت).
* `status` بيرجع `0` لو الـ tag موجود، `1` لو مش موجود، `4` لو QMP مش متاح.
* `save` بيرجع `0` (اتحفظ أو اتخطى لأن الجلسة قصيرة) و`5` لو `savevm` فشل.

---

## 5) في الواجهة

* صفحة **اللعب** فيها صف «الإقلاع السريع» بحالة حقيقية:
  `cold boot` / `restoring…` / `snapshot ready` / `off`.
* بعد كل إقلاع بيظهر سطر بالزمن المقيس، مثال:
  `اتاستأنف في 3200 مللي.` — ولو فوق الميزانية:
  `اتاستأنف في 14500 مللي (أكتر من ميزانية 10 ثواني: الجهاز بطيء).`
* عند الخروج (زرار Stop أو قفل البرنامج) بيظهر مؤشر انتظار قصير أثناء
  `savevm`، وبعدها رسالة: «تم إيقاف الـ VM وحفظ الـ snapshot».
* لو الجلسة قصيرة: «تم إيقاف الـ VM (بدون snapshot: الجلسة كانت قصيرة)».

---

## 6) الاختبارات

| الفحص | الملف |
|---|---|
| ترتيب `stop → savevm → cont` بالظبط | `quickboot/happy-path-order` |
| `savevm` فشل ⇒ `cont` لسه بيتنادى | `quickboot/savevm-failure-still-resumes` |
| `stop` فشل ⇒ مفيش `savevm` | `quickboot/pause-failure-skips-savevm` |
| ترجمة أخطاء HMP | `quickboot/hmp-text-classification` |
| قراءة `info snapshots` (مع تجاهل سطر الفواصل) | `quickboot/info-snapshots-parsing` |
| ميزانية الاستئناف 10 ثواني | `quickboot/restore-budget` |
| تسلسل حقيقي على socket QMP وهمي | `quickboot/real-qmp-sequence` |

آخر رقم: **416 فحص، 0 فشل** (`core/build/eum_tests`).

---

## 7) حدود معروفة

* `savevm` بيكتب كل RAM الضيف: جهاز 8GB ممكن ياخد ثواني على HDD. الميزانية
  بتتكلم عن **الاستئناف**، مش الحفظ.
* gfxstream (حالة GPU) جوه الـ snapshot محتاج QEMU fork بتاع الأندرويد؛ مع
  upstream 8.2 + virgl بنحفظ حالة الـ guest والقرص، وحالة الـ GPU بتتعاد
  تهيئتها. التفاصيل في `docs/11-qemu-fork-build.md`.
* لو الضيف فيه كارت شاشة passthrough (مش مدعوم هنا) الـ snapshot بيبقى غير
  متاح، و`savevm` بيرجّع خطأ واضح بدل ما يكمّل.
