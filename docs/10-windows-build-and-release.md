# بناء ويندوز وإصدار الـ exe

## 1) بناء محلي (MSVC 2022)

```powershell
# من جذر الريبو، في "x64 Native Tools Command Prompt for VS 2022"
cmake -S . -B build -A x64 -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel

build\Release\eum_ui.exe          # الواجهة
build\core\Release\eum.exe        # CLI
build\core\Release\eum_tests.exe  # الاختبارات
```

مفيش اعتماديات خارجية: `CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded` (static CRT) في `CMakeLists.txt`، فمفيش VC++ redist ولا DLLs جنب الـ exe.

### ليه بدون Qt
الواجهة اتكتبت Win32/GDI مباشرة:
- إقلاع فوري (مفيش QML engine ولا تحميل DLLs).
- حجم الـ exe ~ 300KB بعد static link (مقابل ~60MB مع Qt).
- صفر مشاكل نشر/ترخيص LGPL في الملفات اللي بتتوزع.
- نفس الـ `eum-core` المستخدم في الـ CLI والاختبارات — مفيش تكرار منطق.
- الـ QML موجود في `ui/` كمسار اختياري (`-DEUM_WITH_QT=ON`) لو احتجنا UI أعقد لاحقًا.

## 1.1) مسار بديل مبني ومتحقَّق منه: Zig cross-compile

الـ artifacts المنشورة في هذا الـ repo اتبنت بالمسار ده (لأنه بيتنفّذ ويتحقق منه على أي جهاز بدون Visual Studio):

```bash
pip install --break-system-packages ziglang
./scripts/build-windows-cross.sh
# dist/eum_ui.exe (subsystem=GUI)  dist/eum.exe  dist/eum_tests.exe  dist/SHA256SUMS
```

نفس الكود، نفس الأعلام (`-O2`, `-static`)، والنتيجة PE32+ بيستورد **DLLs النظام فقط** (kernel32/user32/gdi32/shell32/ole32/advapi32/powrprof + UCRT الموجود في ويندوز 10+).
الفرق الوحيد: `audio_win.cpp` (WASAPI) بيتبني بـ MSVC فقط لأن `<wrl/client.h>` مش موجود في headers الـ mingw — وهو مكوّن مرجعي للـ QEMU patch مش داخل الواجهة.

## 2) البناء في CI (اللي بيصدر الـ artifacts)

`.github/workflows/build-windows.yml`:

| الخطوة | المخرج |
|---|---|
| `cmake --build ... --parallel` | `eum_ui.exe`, `eum.exe`, `eum_tests.exe` |
| `eum_tests.exe` | 156 فحص (يفشل الـ job لو أي واحد فشل) |
| smoke | `doctor --json`, `plan`, `keymap export/validate`, `bench` |
| upload-artifact | `eum-windows-x64` (الـ exes + sha256) |
| job `msvc` | اختياري (`continue-on-error`) — التحقق النهائي على جهاز فيه VS 2022 |

> **مهم:** الـ artifact بيترفع حتى لو البناء فشل (`if: always()`)، وبيحتوي `build.log`. ده متعمّد: تشخيص فشل MSVC من غير سجلات مستحيل.

`.github/workflows/ci.yml` بيغطي لينكس (gcc + ASan + بوّابة منع الغش) وMSVC.

## 3) الإصدار

```powershell
# محليًا
powershell -File scripts/package.ps1 -Version 0.2.0 -Sign

# أو من tag
git tag v0.2.0 && git push origin v0.2.0
```

`package.ps1` بيرفض التوقيع لو الـ GPL source tarball مش موجود (التزام GPLv2)، وبيتحقق من التوقيع بعد التوقيع (`signtool verify /pa`)، وبيفشل لو الحجم > 1.5GB.

## 4) تشغيل الـ VM فعليًا (اللي محتاج QEMU)

```
EUM\
 ├─ eum_ui.exe
 ├─ eum.exe
 ├─ qemu\qemu-system-x86_64.exe     ← بيتحط هنا (build من qemu-patch/)
 └─ %LOCALAPPDATA%\EUM\
     ├─ images\system.qcow2          ← صورة x86_64
     ├─ instances\main.0.qcow2       ← overlay لكل instance
     ├─ profiles\default.json
     └─ shared\                       ← المجلد المشترك (9p)
```

لو `qemu\` مش موجود، الواجهة بتشرح ده وبتفضل شغالة لكل الإعدادات/التشخيص/المحرر.

## 5) استكشاف أخطاء MSVC

| العرض | السبب المتوقع |
|---|---|
| `LNK1104: cannot open file 'gdi32.lib'` | تشغيل CMake من shell مش Dev Prompt — استخدم `-A x64` مع VS 2022 مثبت الـ C++ workload |
| `error C1083: windows.h` | نفس السبب أعلاه (Windows SDK) |
| نصوص عربية متلخبطة | لازم `/utf-8` (موجود في `CMakeLists.txt`)، والملفات UTF-8 بدون BOM |
| `eum_ui.exe` بيفتح ويقفل | شوف Event Viewer، أو شغّل من cmd وشوف رسالة الـ exit |
