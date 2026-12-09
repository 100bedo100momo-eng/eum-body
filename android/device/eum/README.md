# EUM device overlay

Drop-in files for the minimal AOSP 11 x86_64 product:

- `packages.mk`  — the only apps that ship, plus an explicit "not included" list.
- `props.mk`     — guest-side tuning that actually moves frame time and memory.

## Wiring into the tree

```makefile
# device/eum/minimal/eum_x86_64.mk
$(call inherit-product, $(SRC_TARGET_DIR)/product/core_64_bit.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/aosp_base_telephony.mk)
$(call inherit-product, device/eum/minimal/packages.mk)
$(call inherit-product, device/eum/minimal/props.mk)

PRODUCT_NAME   := eum_x86_64
PRODUCT_DEVICE := eum
PRODUCT_BRAND  := EUM
PRODUCT_MODEL  := EUM Android VM
```

Then `lunch eum_x86_64-userdebug && make systemimage`.

## Native bridge

`ro.dalvik.vm.native.bridge` is intentionally **not** set: `libndk_translation`
is proprietary and may not be redistributed with EUM. Images built by Google
(Android Studio's `google_apis` x86_64 images) already carry it and can be
imported by the user. See `docs/03-image-build.md` and `docs/01` section 4.
