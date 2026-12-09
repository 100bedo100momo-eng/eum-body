/*
 * EUM Emulator - reference implementation of the `eum-input` chardev.
 *
 * STATUS: design reference, NOT a complete QEMU patch and NOT compiled here.
 * It shows the exact shape of the change (chardev backend + virtio-input glue)
 * so the Phase-3 engineer does not have to re-derive the architecture.
 *
 * Target: Android Emulator QEMU fork (gfxstream), QEMU 8.x tree.
 * Wire format: 24-byte InputPacket from core/include/eum/ring.hpp.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later  (linked into QEMU)
 */
#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "chardev/char.h"
#include "hw/input/virtio-input.h"
#include "qapi/error.h"

#define EUM_PACKET_SIZE 24

typedef struct {
    CharBackend chr;
    VirtIOInputHID *touch;
    QEMUTimer *kick_timer;   /* poll cadence when the pipe has no event support */
    uint32_t poll_us;
    uint64_t inject_count;
} EumInputState;

/* Little-endian decode; matches InputPacket's fixed 24-byte layout. */
typedef struct {
    int64_t  qpc_us;
    uint16_t type;
    uint8_t  slot;
    uint8_t  phase;      /* 0=down 1=move 2=up */
    uint16_t pressure;
    uint16_t flags;
    float    x;
    float    y;
} EumPacket;

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint64_t rd64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) {
        v = (v << 8) | p[i];
    }
    return v;
}
static inline float rdf32(const uint8_t *p)
{
    uint32_t bits = (uint32_t)rd16(p) | ((uint32_t)rd16(p + 2) << 16);
    float f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

static void eum_decode(const uint8_t *buf, EumPacket *out)
{
    out->qpc_us   = (int64_t)rd64(buf);
    out->type     = rd16(buf + 8);
    out->slot     = buf[10];
    out->phase    = buf[11];
    out->pressure = rd16(buf + 12);
    out->flags    = rd16(buf + 14);
    out->x        = rdf32(buf + 16);
    out->y        = rdf32(buf + 20);
}

/*
 * Inject one touch sample. Coordinates arrive normalised 0..1 and are scaled to
 * the abs-axis range the virtio-multitouch device advertised at init, so the
 * guest sees the same mapping regardless of the configured resolution.
 */
static void eum_inject_touch(EumInputState *s, const EumPacket *p)
{
    int x = (int)(p->x * 32767.0f);
    int y = (int)(p->y * 32767.0f);
    int slot = p->slot % 10;

    switch (p->phase) {
    case 0: /* down */
        qemu_input_queue_btn(s->touch->qdev, INPUT_BUTTON_LEFT, true);
        qemu_input_queue_abs(s->touch->qdev, ABS_MT_TRACKING_ID, slot);
        qemu_input_queue_abs(s->touch->qdev, ABS_MT_POSITION_X, x);
        qemu_input_queue_abs(s->touch->qdev, ABS_MT_POSITION_Y, y);
        qemu_input_queue_abs(s->touch->qdev, ABS_MT_PRESSURE, p->pressure);
        qemu_input_event_sync();
        break;
    case 1: /* move */
        qemu_input_queue_abs(s->touch->qdev, ABS_MT_TRACKING_ID, slot);
        qemu_input_queue_abs(s->touch->qdev, ABS_MT_POSITION_X, x);
        qemu_input_queue_abs(s->touch->qdev, ABS_MT_POSITION_Y, y);
        qemu_input_event_sync();
        break;
    case 2: /* up */
        qemu_input_queue_abs(s->touch->qdev, ABS_MT_TRACKING_ID, -1);
        qemu_input_event_sync();
        break;
    default:
        break;
    }
    s->inject_count++;
}

static int eum_input_can_read(void *opaque)
{
    EumInputState *s = opaque;
    /* Only accept whole packets: a partial read would desynchronise the stream. */
    return qemu_chr_be_can_write(s->chr.chr) >= EUM_PACKET_SIZE ? EUM_PACKET_SIZE : 0;
}

static void eum_input_read(void *opaque, const uint8_t *buf, int size)
{
    EumInputState *s = opaque;
    EumPacket p;

    if (size != EUM_PACKET_SIZE) {
        return; /* defensive: the host must never fragment a packet */
    }
    eum_decode(buf, &p);
    if (p.type == 0) {
        eum_inject_touch(s, &p);
    }
    /* type 1 (keyboard) and type 2 (mode switch) handled by the same entry
     * point in the real patch via qemu_input_event_send_key_number(). */
}

static void eum_input_event(void *opaque, QEMUChrEvent event)
{
    EumInputState *s = opaque;
    if (event == CHR_EVENT_OPENED) {
        timer_mod(s->kick_timer, qemu_clock_get_us(QEMU_CLOCK_REALTIME) + s->poll_us);
    }
}

/* Poll cadence: 250 us bounds the host->guest hop without busy-waiting a core. */
static void eum_kick_timer(void *opaque)
{
    EumInputState *s = opaque;
    if (qemu_chr_be_is_fe_open(s->chr.chr)) {
        qemu_chr_be_event(s->chr.chr, CHR_EVENT_OUT);
    }
    timer_mod(s->kick_timer, qemu_clock_get_us(QEMU_CLOCK_REALTIME) + s->poll_us);
}

static void eum_input_chr_open(Chardev *chr, ChardevBackend *backend,
                               bool *be_opened, Error **errp)
{
    /* The underlying transport is a Windows named pipe opened by QEMU core
     * (`-chardev pipe,path=...`); this backend only decodes packets. */
    *be_opened = true;
}

static void eum_input_chr_finalize(Object *obj) { /* no dynamic state */ }

static void eum_input_chr_class_init(ObjectClass *oc, void *data)
{
    ChardevClass *cc = CHARDEV_CLASS(oc);
    cc->open = eum_input_chr_open;
    cc->chr_write = NULL;         /* input-only */
    cc->chr_can_read = eum_input_can_read;
    cc->chr_read = eum_input_read;
    cc->chr_event = eum_input_event;
}

static const TypeInfo eum_input_type = {
    .name = TYPE_CHARDEV_EUM_INPUT,
    .parent = TYPE_CHARDEV,
    .instance_size = sizeof(EumInputState),
    .class_init = eum_input_chr_class_init,
    .instance_finalize = eum_input_chr_finalize,
};

static void eum_input_register_types(void)
{
    type_register_static(&eum_input_type);
}
type_init(eum_input_register_types);
