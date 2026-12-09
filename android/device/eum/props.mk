# EUM Emulator - guest-side tuning for low latency and low footprint.
# These are the settings that actually move frame time; everything else is noise.

# --- Graphics -----------------------------------------------------------------
# gfxstream exposes GLES/Vulkan; SkiaGL keeps UI composition on the GPU instead
# of burning guest CPU (which is the scarcest resource under ARM translation).
PRODUCT_PROPERTY_OVERRIDES += \
    ro.hwui.renderer=skiagl \
    debug.hwui.render_dirty_regions=false \
    debug.sf.disable_backpressure=0

# Two buffers is the latency sweet spot: 3 buffers hide jank but add a frame of
# input-to-photon latency, which is the opposite of what a shooter needs.
PRODUCT_PROPERTY_OVERRIDES += \
    ro.surface_flinger.max_frame_buffers=2 \
    ro.surface_flinger.vsync_event_phase_offset_ns=0 \
    ro.surface_flinger.use_content_detection_for_refresh_rate=false

# --- Audio --------------------------------------------------------------------
PRODUCT_PROPERTY_OVERRIDES += \
    af.fast_track_multiplier=1 \
    ro.audio.flinger_standbytime_ms=2000 \
    ro.audio.monitorRotation=false

# --- Runtime ------------------------------------------------------------------
# speed-profile: faster cold start than "verify", cheaper than full "speed".
PRODUCT_PROPERTY_OVERRIDES += \
    dalvik.vm.dex2oat-filter=speed-profile \
    dalvik.vm.image-dex2oat-filter=speed \
    dalvik.vm.usejit=true \
    dalvik.vm.jitthreshold=2048

# --- No telemetry / no background work ----------------------------------------
PRODUCT_PROPERTY_OVERRIDES += \
    ro.config.nocheckin=1 \
    ro.telephony.default_network=0 \
    persist.sys.strictmode.disable=true

# --- Networking (virtio-net NAT) ----------------------------------------------
PRODUCT_PROPERTY_OVERRIDES += \
    wifi.interface=wlan0 \
    ro.network.avoid_bad_wifi=0
