# بناء صورة Android خفيفة + مسار ترجمة ARM

> **تحذير قبل أي حاجة:** الجزء ده **مش ممكن ينفّذ جوه بيئة الـ sandbox الحالية** (Linux محدود الموارد). محتاج آلة build حقيقية. و**قبل** ما تصرف ساعات build، اقرأ قسم الترخيص في الآخر — لأنه ممكن يغيّر كل الحسابات.

---

## 1) المتطلبات

| البند | الحد الأدنى | المفضّل |
|---|---|---|
| OS | Ubuntu 22.04 LTS | Ubuntu 22.04 LTS |
| CPU | 8 cores | 16–32 cores |
| RAM | 16GB | 32–64GB |
| Disk | 250GB | 400GB+ NVMe |
| أدوات | `repo`, `git`, OpenJDK 11, `ccache`, `python3` | + `soong` cache على SSD |

```bash
# على آلة build (مش جوه الـ sandbox)
sudo apt install -y git curl openjdk-11-jdk python3 ccache rsync unzip
mkdir -p ~/bin && curl https://storage.googleapis.com/git-repo-downloads/repo > ~/bin/repo
chmod +x ~/bin/repo && export PATH=~/bin:$PATH
```

---

## 2) بناء AOSP 11 x86_64 (المسار الأساسي)

```bash
# (script في android/fetch_aosp.sh — نفس الأوامر)
repo init -u https://android.googlesource.com/platform/manifest -b android-11.0.0_r48
repo sync -c -j"$(nproc)" --no-tags --optimized-fetch

source build/envsetup.sh
lunch aosp_x86_64-userdebug      # مش sdk_phone: عايزين minimal
make -j"$(nproc)" systemimage
```

### 2.1 تقليص الصورة (الأهم)

| الإجراء | التوفير التقديري |
|---|---|
| حذف GApps/Play Services (مش موجودة أصلاً في `aosp_*` — دي ميزة) | 300–500MB |
| استبدال launcher بـ `Launcher3QuickStep` مُقلّم أو launcher بسيط (QML/ويب) | 30–60MB |
| حذف: Chrome, Calendar, Contacts, Dialer, Messaging, Email, Gallery, Camera, Music, Print, WallpaperPicker | 150–250MB |
| حذف: `com.android.webview` واستخدام `WebView` provider بديل عند الحاجة | 80–120MB |
| حذف مكتبات 32-bit من الـ image (اختياري — بيكسر بعض التطبيقات) | 100–200MB |
| تعطيل: statsd, traced, dumpsys services, `logd` verbose, Settings suggestions, Telephony غير ضروري | 20–40MB + RAM |
| تكبير `system` partitions وإزالة `.odex` غير المستخدم (`WITH_DEXPREOPT := false` ثم `speed-profile`) | 50–100MB |

**الحجم النهائي المستهدف:** `system.img` = 650–800MB قبل الضغط، 550–700MB في qcow2 مضغوط.

### 2.2 قائمة الحزم (نموذج `device/eum/minimal/packages.mk`)

```makefile
PRODUCT_PACKAGES += \
    LauncherEum \
    SystemUI \
    SettingsEum \
    WebViewEum \
    EumInputProbe        # APK صغير لقياس latency داخل الـ guest

# ممنوع: GmsCore, Phonesky, PlayAutoInstall, PartnerSetup, *Telemetry*
```

### 2.3 إعدادات الـ guest المهمة للأداء

```properties
# system.prop / device.mk
ro.hwui.renderer=skiagl          # والـ gfxstream GLES يفضل Vulkan/Skia
debug.hwui.render_dirty_regions=false
ro.surface_flinger.max_frame_buffers=2
ro.surface_flinger.vsync_event_phase_offset_ns=0
persist.sys.ui.hw=1
af.fast_track_multiplier=1       # AudioFlinger low latency
ro.audio.flinger_standbytime_ms=2000
dalvik.vm.dex2oat-filter=speed   # أول مرة أبطأ، بعدها أسرع
wifi.interface=wlan0             # NAT عبر virtio-net
```

---

## 3) مسار ترجمة ARM — الخطوات الملموسة

### 3.1 التحقق من وجود الـ native bridge في صورتك

```bash
adb shell getprop ro.dalvik.vm.native.bridge
# متوقع: libndk_translation.so   (أو libhoudini.so على صور قديمة)

adb shell getprop ro.product.cpu.abilist
# متوقع: x86_64,x86,arm64-v8a,armeabi-v7a   ← لو ARM مش موجود، الترجمة مش مفعّلة
```

### 3.2 تفعيل (لو مبني من AOSP بدل صورة Google)

- لازم `libndk_translation.so` + `libndk_translation_arm64.so` (أو ما يعادلها) + `linker64` supporting namespace.
- `PRODUCT_PROPERTY_OVERRIDES += ro.dalvik.vm.native.bridge=libndk_translation.so`
- `PRODUCT_PROPERTY_OVERRIDES += ro.enable.native.bridge.exec=1`
- **مش بنكتب الكود ده من الصفر** — الملفات نفسها مش مفتوحة المصدر، وده بالظبط سبب المانع القانوني.

### 3.3 البديل العملي للـ Prototype

استخدم **صورة Google APIs x86_64 الموجودة عند المستخدم** (اللي بيجيبها مع Android Studio)، واستوردها:

```bash
# في EUM: Settings > Image > Import
# السكربت بيعمل:
qemu-img convert -O qcow2 system.img system.qcow2
qemu-img resize system.qcow2 +4G
qemu-img create -f qcow2 -b system.qcow2 -F qcow2 userdata.qcow2
```

ده **قانوني** (المستخدم بيستخدم الصورة بنفسه)، لكنه **مش تجربة مستخدم جيدة** — لازم نكون صريحين في الـ README والـ wizard.

---

## 4) الترخيص — الجزء اللي بيتحدد منه مستقبل المنتج

| المكوّن | الترخيص | إيه المسموح في منتج تجاري؟ |
|---|---|---|
| AOSP (Android 11) | Apache-2.0 (+ BSD في بعض الملفات) | ✅ توزيع وتعديل، مع الحفاظ على الإشعارات |
| QEMU | GPLv2 | ✅ توزيع **بشرط** توفير المصدر الكامل (بما فيه patches بتاعتنا) + عرض مكتوب |
| gfxstream | Apache-2.0 | ✅ |
| ANGLE | BSD-3 | ✅ |
| virglrenderer | MIT | ✅ |
| Qt 6 | LGPLv3 / تجاري | ✅ مع ربط ديناميكي + إتاحة استبدال المكتبات، أو شراء ترخيص |
| NSIS | zlib/libpng | ✅ |
| **libndk_translation** | **احتكاري — مملوك Google** | 🚫 **ممنوع إعادة التوزيع** بدون عقد |
| **Intel Houdini** | احتكاري، متوقف | 🚫 مش قابل للترخيص |
| **GMS (Play Services)** | احتكاري | 🚫 ممنوع التضمين |
| **PUBG Mobile / أسماء Tencent** | علامات تجارية | ⚠️ ممنوع استخدامها في اسم المنتج أو الشعار |

**الخلاصة:** كل حاجة **إلا** الترجمة ممكن تتوزع بشكل نظيف. الترجمة هي البند الوحيد اللي بيحوّل المشروع من "ممكن" لـ"محتاج عقد".

---

## 5) قابلية إعادة البناء (Reproducible)

- تثبيت كل الإصدارات: `repo` manifest ثابت + `--save-commit`، إصدارات Ubuntu/Qt/MSVC موثقة في `docs/08-roadmap.md`.
- `SOURCE_DATE_EPOCH` للـ image، و`-ffile-prefix-map` / `/Brepro` للـ binaries.
- صفر اعتماديات شبكية في الـ core (مفيش package manager في مسار البناء) — الـ JSON parser مكتوب عندنا لهذا السبب.
- checksums لكل ملف في `dist/SHA256SUMS` + توقيع minisign اختياري للتحقق المستقل.

---

## 6) حجم الصورة النهائي والتحقق

```bash
qemu-img info system.qcow2          # virtual size / disk size
du -sh dist/                        # الحجم الفعلي
```

الهدف: `dist/` الكامل < 1.5GB مضغوط. لو تعدّى، الأولوية للحذف من الصورة (تطبيقات) مش من الـ binaries.
