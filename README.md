# EUM — محاكي Android خفيف لألعاب الـ shooter على Windows

> **Prototype هندسي (الخطوة 1 + 2 من خطة التنفيذ).** تقرير الجدوى والمعمارية جاهز، والـ core مكتوب ومُختبَر (130 فحص). الـ VM نفسه لسه محتاج بناء QEMU fork + صورة Android على آلة ويندوز/Linux — تفاصيل بصراحة تحت.

[![ci](https://img.shields.io/badge/tests-130%20passing-brightgreen)](core/tests/test_main.cpp)
[![license](https://img.shields.io/badge/license-Apache--2.0-blue)](LICENSE)

---

## ⚠️ اقرأ ده الأول (تحذير الحظر)

**PUBG Mobile ملك Tencent، وهم بيدعموا GameLoop بس بشكل رسمي.** أي محاكي تاني ممكن يتكشف ويتم حظر الحساب — والقرار بيد Tencent مش بيدنا. EUM **مش بيحاول يخفي إنه محاكي**، ومفيش فيه أي آلية للتحايل على أنظمة الكشف، ومفيش أي ميزة غش (Aimbot / Anti-recoil / أتمتة تصويب). **الاستخدام على مسؤوليتك.**

*PUBG Mobile is a trademark of Tencent. EUM is not affiliated with or endorsed by Tencent. No detection bypass, no cheating features. Use at your own risk.*

---

## الحكم بصراحة (من `docs/01-feasibility-report.md`)

| البند المطلوب | الحكم | ليه |
|---|---|---|
| QEMU + WHPX | ✅ واقعي | يتعايش مع Hyper-V/WSL2 |
| صورة Android منزوعة < 900MB | ✅ واقعي | AOSP 11 x86_64 بدون GApps |
| gfxstream + ANGLE | ⚠️ واقعي بشرط | يحتاج fork الـ Android Emulator QEMU |
| **ترجمة ARM** | 🚫 **مانع قانوني** | `libndk_translation` مِلك Google وممنوع إعادة توزيعه |
| **PUBG 60 FPS على 4GB/iGPU** | ❌ غير واقعي | الترجمة بتاكل 40–90% من زمن الإطار → التوقع 25–35 FPS @720p |
| إقلاع < 10s | ⚠️ جزئيًا | أول مرة 25–40s، من snapshot 3–8s |
| **إدخال < 10ms** | ✅ واقعي (مع إعادة تعريف) | إدخال→تطبيق ~1.6ms؛ glass-to-photon بطبيعته 20–60ms |
| RAM < 3GB | ⚠️ على Low فقط | Balanced بيبقى ~4.6GB |
| صفر إعلانات/تليمتري | ✅ | قرار تصميمي مفروض في الكود |

التقرير الكامل + المقارنات (WHPX vs AEHD، gfxstream vs virgl، Android 9/11/13، Houdini vs NDK translation) في **[`docs/01-feasibility-report.md`](docs/01-feasibility-report.md)**.

---

## إيه اللي شغال فعلاً الآن

الـ core (C++20، **صفر اعتماديات خارجية**) بيتبني وبيعدّي الاختبارات على أي منصة:

```bash
cd core && ./build.sh && ./build/eum_tests
# 130 checks, 0 failures
```

| الأمر | بيعمل إيه |
|---|---|
| `eum doctor --ar` | تشخيص كامل (BIOS/WHPX/GPU/Power/Disk) مع خطوات الحل بالعربي |
| `eum plan --preset balanced` | سطر QEMU الكامل اللي هيتنفّذ + ملاحظات وتحذيرات |
| `eum keymap export-default pubg.json` | بروفايل PUBG جاهز (17 زر + حساسية لكل سكوب + ماكرو قانوني) |
| `eum keymap validate x.json` | تحقق كامل + **رفض أي ماكرو قتالي** |
| `eum bench` | قياس فعلي لمسار الإدخال |
| `eum lat` | ميزانية الـ latency مرحلة بمرحلة |

مثال حقيقي من `eum bench` (بيئة التطوير، g++ 12):

```
mouse->camera            :      5.0 ns/event
tap->touch events        :    184.9 ns/tap
spsc ring push+pop       :     12.9 ns/packet
frame pacer (60 Hz, 10 s): frames=600 missed=0 p99_jitter=0.267 ms
```

وسطر QEMU الحقيقي من `eum plan`:

```
qemu-system-x86_64.exe -machine q35,usb=off,vmport=off,smm=off -accel whpx -cpu max
  -smp 3,cores=3,threads=1,sockets=1 -m 3072 -device virtio-blk-pci,... -device virtio-gpu-pci,blob=true
  -gpu host,api=d3d11 -audiodev wasapi,id=aud0,buffer-ms=10 -chardev pipe,id=in0,path=\\.\pipe\eum-input-main-0
  -device virtio-multitouch-pci,chardev=in0 -loadvm quickboot -qmp pipe:\\.\pipe\eum-qmp-main-0
```

## إيه اللي **مش** شغال بعد (بصراحة)

| المكوّن | الحالة | إيه المطلوب |
|---|---|---|
| تشغيل VM فعلي | كود ويندوز مرجعي فقط | ويندوز + QEMU fork مبني |
| gfxstream / quick boot | تصميم + patches مرجعية | build الـ fork (`qemu-patch/`) |
| صورة Android | سكربتات + قائمة حزم | آلة build لينكس 400GB (`docs/03`) |
| محرر الأزرار (UI) | QML كامل + bridge | Qt 6.5 SDK |
| installer / توقيع | NSIS + سكربتات | شهادة EV + NSIS |
| WASAPI / raw input | كود Win32 كامل | ويندوز للتجميع والقياس |

---

## الهيكل

```
core/        C++20: json, keymap, input, ring, config, vmm, diagnostics + CLI + tests
ui/          Qt6 Quick: Main, KeyMapper, Settings, Diagnostics, FirstRun (+ backend bridge)
docs/        تقرير الجدوى، المعمارية، بناء الصورة، الأداء، القانون، القبول، الـ ADRs
qemu-patch/  تصميم + كود مرجعي لـ eum-input chardev (GPLv2)
android/     سكربتات بناء الصورة (تُنفّذ على Linux)
installer/   NSIS
scripts/     build.ps1, package.ps1, soak.ps1
```

## أوامر ويندوز (لما تحط MSVC + Qt)

```powershell
powershell -File scripts/build.ps1 -Config Release
powershell -File scripts/package.ps1 -Version 0.1.0 -Sign
powershell -File scripts/soak.ps1 -Hours 3
```

---

## مبادئ غير قابلة للتفاوض

1. **مفيش غش.** أي ماكرو بيلمس التصويب/الإطلاق بيترفض في الكود (`audit_macros`) مش بس في الـ UI.
2. **مفيش إخفاء للمحاكي.** ممنوع تعديل بصمات الجهاز/المنتج بغرض التمويه.
3. **مفيش تليمتري افتراضي.** أي إرسال محتاج موافقة صريحة ومحتوى مرئي.
4. **مفيش اعتماديات خارجية** في الـ core → build قابل للتكرار وتدقيق بسيط.
5. **الأرقام بتتقاس.** كل ادعاء أداء لازم يبقى معاه أداة قياس (docs/05).

## الترخيص

كود EUM: Apache-2.0 (`LICENSE`). المكوّنات المضمّنة في التوزيع النهائي (QEMU GPLv2، AOSP Apache-2.0، gfxstream، ANGLE، Qt LGPLv3) ملتزم بها في [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md) — بما فيها **التزام توفير مصدر QEMU الكامل**.
