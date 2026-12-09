# EUM Emulator - minimal product packages for the Android 11 x86_64 image.
# Include from the product makefile:  $(call inherit-product, device/eum/minimal/packages.mk)
#
# Rule of thumb: if a package is not needed to boot, run a game, or configure
# the VM, it does not ship. Every KB here is paid for on every install.

PRODUCT_PACKAGES += \
    LauncherEum \
    SystemUI \
    SettingsEum \
    EumInputProbe

# Deliberately NOT included (each is 10-200 MB and/or phones home):
#   GmsCore, Phonesky, PartnerSetup, PlayAutoInstallConfig
#   Chrome, Calendar, Contacts, Dialer, Messaging, Email, Gallery2, Camera2
#   Music, PrintSpooler, WallpaperPicker, QuickSearchBox, CalendarProvider
#   CarrierConfig, TelephonyProvider (no cellular radio in the VM)
#   statsd (telemetry daemon), traced, incidentd, dumpsys verbose helpers

# Debug-only: keep adb for the soak/probe tooling, strip it from release images.
ifeq ($(EUM_DEBUG_IMAGE),true)
PRODUCT_PACKAGES += adbd
endif

# Native bridge: NOT set here on purpose.
#   ro.dalvik.vm.native.bridge=libndk_translation.so requires a proprietary
#   binary that EUM may not redistribute. Import-only images (built by Google)
#   already carry it; our own builds must not (see docs/03 section 4).

PRODUCT_PROPERTY_OVERRIDES += \
    ro.product.name=eum_x86_64 \
    ro.product.device=eum \
    ro.eum.build=1
