// USB keyboard support for Retro-Go (ESP32-S3, USB-OTG pins GPIO19 = D-, GPIO20 = D+).
//
// Talks to any USB keyboard that has a HID "boot keyboard" interface (nearly all of them)
// and turns the pressed keys into RG_KEY_* bits. rg_input.c ORs those bits into the normal
// gamepad state, so every emulator gets keyboard control without any per-game changes.
//
// Only compiled when the build defines RG_ENABLE_USB_KEYBOARD (see CMakeLists.txt).

#include "rg_system.h"

#if defined(ESP_PLATFORM) && defined(RG_ENABLE_USB_KEYBOARD)

#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_intr_alloc.h>
#include "usb/usb_host.h"

// ---------------------------------------------------------------------------------------
// Key mapping. Left column is the USB HID usage code of the key, right column is the
// Retro-Go button it presses. Edit this table to change the layout.
// ---------------------------------------------------------------------------------------
typedef struct
{
    uint8_t usage;
    uint32_t button;
} kbd_map_t;

static const kbd_map_t keymap[] = {
    // Movement: W A S D and the arrow keys
    {0x1A, RG_KEY_UP},    // W
    {0x16, RG_KEY_DOWN},  // S
    {0x04, RG_KEY_LEFT},  // A
    {0x07, RG_KEY_RIGHT}, // D
    {0x52, RG_KEY_UP},    // Arrow up
    {0x51, RG_KEY_DOWN},  // Arrow down
    {0x50, RG_KEY_LEFT},  // Arrow left
    {0x4F, RG_KEY_RIGHT}, // Arrow right

    // Action buttons on the numpad (works with NumLock on or off)
    {0x5C, RG_KEY_B}, // Numpad 4: jump  (SNES B)
    {0x60, RG_KEY_A}, // Numpad 8: spin  (SNES A)
    {0x5D, RG_KEY_X}, // Numpad 5: SNES X
    {0x5E, RG_KEY_Y}, // Numpad 6: SNES Y (run / throw)

    // Shoulder buttons
    {0x14, RG_KEY_L}, // Q
    {0x08, RG_KEY_R}, // E

    // Start / Select
    {0x28, RG_KEY_START},  // Enter
    {0x58, RG_KEY_START},  // Numpad Enter
    {0x2A, RG_KEY_SELECT}, // Backspace (Right Shift also works, see below)

    // Retro-Go menus
    {0x29, RG_KEY_MENU},   // Esc
    {0x2B, RG_KEY_OPTION}, // Tab
};

#define MOD_RIGHT_SHIFT 0x20
#define MOD_RIGHT_SHIFT_BUTTON RG_KEY_SELECT

// ---------------------------------------------------------------------------------------

static volatile uint32_t kbd_state = 0;

static usb_host_client_handle_t client_hdl = NULL;
static usb_device_handle_t dev_hdl = NULL;
static usb_transfer_t *in_xfer = NULL;
static usb_transfer_t *ctrl_xfer = NULL;

static uint8_t pending_addr = 0; // address of a newly plugged device (0 = none)
static bool dev_dead = false;    // device unplugged or failed, needs cleanup
static bool claimed = false;
static bool in_active = false;   // interrupt IN transfer is in flight
static bool ctrl_active = false; // control transfer is in flight
static uint8_t iface_num = 0, iface_alt = 0, ep_addr = 0;
static uint16_t ep_mps = 8;

static void process_report(const uint8_t *r, int len)
{
    if (len < 8)
        return;
    if (r[2] == 0x01) // "too many keys pressed" - keep the previous state
        return;

    uint32_t state = 0;
    if (r[0] & MOD_RIGHT_SHIFT)
        state |= MOD_RIGHT_SHIFT_BUTTON;

    for (int i = 2; i < 8; i++)
    {
        if (r[i] < 4)
            continue;
        for (size_t j = 0; j < sizeof(keymap) / sizeof(keymap[0]); j++)
        {
            if (keymap[j].usage == r[i])
                state |= keymap[j].button;
        }
    }
    kbd_state = state;
}

static void in_cb(usb_transfer_t *t)
{
    if (t->status == USB_TRANSFER_STATUS_COMPLETED)
    {
        process_report(t->data_buffer, t->actual_num_bytes);
        if (!dev_dead && usb_host_transfer_submit(t) == ESP_OK)
            return; // keep listening
    }
    in_active = false;
    dev_dead = true;
}

static void start_in_transfer(void)
{
    if (!in_xfer && usb_host_transfer_alloc(ep_mps, 0, &in_xfer) != ESP_OK)
    {
        in_xfer = NULL;
        dev_dead = true;
        return;
    }
    in_xfer->device_handle = dev_hdl;
    in_xfer->bEndpointAddress = ep_addr;
    in_xfer->num_bytes = ep_mps;
    in_xfer->callback = in_cb;
    in_xfer->context = NULL;
    in_xfer->timeout_ms = 0;
    if (usb_host_transfer_submit(in_xfer) == ESP_OK)
        in_active = true;
    else
        dev_dead = true;
}

static void ctrl_cb(usb_transfer_t *t)
{
    ctrl_active = false;
    // The result doesn't matter much: keyboards that refuse SET_PROTOCOL already speak boot format.
    if (!dev_dead)
        start_in_transfer();
}

static void close_device(void)
{
    kbd_state = 0;
    if (in_xfer)
    {
        usb_host_transfer_free(in_xfer);
        in_xfer = NULL;
    }
    if (ctrl_xfer)
    {
        usb_host_transfer_free(ctrl_xfer);
        ctrl_xfer = NULL;
    }
    if (claimed)
    {
        usb_host_interface_release(client_hdl, dev_hdl, iface_num);
        claimed = false;
    }
    usb_host_device_close(client_hdl, dev_hdl);
    dev_hdl = NULL;
    dev_dead = false;
    RG_LOGI("USB keyboard removed");
}

static bool find_keyboard_interface(const usb_config_desc_t *cfg)
{
    const uint8_t *p = (const uint8_t *)cfg;
    const uint16_t total = cfg->wTotalLength;
    bool in_kbd_iface = false;

    for (uint16_t off = 0; off + 2 <= total && p[off] >= 2 && off + p[off] <= total; off += p[off])
    {
        const uint8_t *d = p + off;
        if (d[1] == 4 && d[0] >= 9) // interface descriptor
        {
            // class 3 = HID, subclass 1 = boot interface, protocol 1 = keyboard
            in_kbd_iface = (d[5] == 3 && d[6] == 1 && d[7] == 1);
            if (in_kbd_iface)
            {
                iface_num = d[2];
                iface_alt = d[3];
            }
        }
        else if (d[1] == 5 && d[0] >= 7 && in_kbd_iface) // endpoint descriptor
        {
            if ((d[2] & 0x80) && (d[3] & 0x03) == 0x03) // interrupt IN
            {
                ep_addr = d[2];
                ep_mps = (d[4] | (d[5] << 8)) & 0x7FF;
                if (ep_mps < 8)
                    ep_mps = 8;
                return true;
            }
        }
    }
    return false;
}

static void open_device(uint8_t addr)
{
    const usb_config_desc_t *cfg = NULL;

    if (usb_host_device_open(client_hdl, addr, &dev_hdl) != ESP_OK)
    {
        dev_hdl = NULL;
        return;
    }
    if (usb_host_get_active_config_descriptor(dev_hdl, &cfg) != ESP_OK || !find_keyboard_interface(cfg))
    {
        // Not a keyboard (flash drive, mouse, ...). Let go of it.
        usb_host_device_close(client_hdl, dev_hdl);
        dev_hdl = NULL;
        return;
    }
    if (usb_host_interface_claim(client_hdl, dev_hdl, iface_num, iface_alt) != ESP_OK)
    {
        usb_host_device_close(client_hdl, dev_hdl);
        dev_hdl = NULL;
        return;
    }
    claimed = true;
    dev_dead = false;
    RG_LOGI("USB keyboard connected (interface %d, endpoint 0x%02X)", iface_num, ep_addr);

    // Ask the keyboard to use the simple 8-byte boot report format
    if (usb_host_transfer_alloc(sizeof(usb_setup_packet_t), 0, &ctrl_xfer) == ESP_OK)
    {
        usb_setup_packet_t *setup = (usb_setup_packet_t *)ctrl_xfer->data_buffer;
        setup->bmRequestType = 0x21; // host to device, class, interface
        setup->bRequest = 0x0B;      // SET_PROTOCOL
        setup->wValue = 0;           // 0 = boot protocol
        setup->wIndex = iface_num;
        setup->wLength = 0;
        ctrl_xfer->device_handle = dev_hdl;
        ctrl_xfer->bEndpointAddress = 0;
        ctrl_xfer->num_bytes = sizeof(usb_setup_packet_t);
        ctrl_xfer->callback = ctrl_cb;
        ctrl_xfer->context = NULL;
        ctrl_xfer->timeout_ms = 1000;
        if (usb_host_transfer_submit_control(client_hdl, ctrl_xfer) == ESP_OK)
        {
            ctrl_active = true;
            return;
        }
    }
    start_in_transfer(); // could not send SET_PROTOCOL, just try listening anyway
}

static void client_event_cb(const usb_host_client_event_msg_t *msg, void *arg)
{
    switch (msg->event)
    {
    case USB_HOST_CLIENT_EVENT_NEW_DEV:
        if (!dev_hdl && !pending_addr)
            pending_addr = msg->new_dev.address;
        break;
    case USB_HOST_CLIENT_EVENT_DEV_GONE:
        if (dev_hdl && msg->dev_gone.dev_hdl == dev_hdl)
            dev_dead = true;
        break;
    default:
        break;
    }
}

static void host_task(void *arg)
{
    while (true)
    {
        uint32_t flags = 0;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
    }
}

static void client_task(void *arg)
{
    const usb_host_client_config_t cfg = {
        .is_synchronous = false,
        .max_num_event_msg = 5,
        .async = {.client_event_callback = client_event_cb, .callback_arg = NULL},
    };

    if (usb_host_client_register(&cfg, &client_hdl) != ESP_OK)
    {
        RG_LOGE("USB client registration failed");
        vTaskDelete(NULL);
        return;
    }

    bool halted = false;
    while (true)
    {
        usb_host_client_handle_events(client_hdl, pdMS_TO_TICKS(100));

        if (pending_addr && !dev_hdl)
        {
            uint8_t addr = pending_addr;
            pending_addr = 0;
            halted = false;
            open_device(addr);
        }

        if (dev_hdl && dev_dead)
        {
            kbd_state = 0; // never leave a button stuck down
            if (!halted && claimed)
            {
                usb_host_endpoint_halt(dev_hdl, ep_addr);
                usb_host_endpoint_flush(dev_hdl, ep_addr);
                halted = true;
            }
            if (!in_active && !ctrl_active)
                close_device();
        }
    }
}

uint32_t rg_usb_kbd_read(void)
{
    return kbd_state;
}

void rg_usb_kbd_init(void)
{
    static bool started = false;
    if (started)
        return;
    started = true;

    const usb_host_config_t cfg = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    if (usb_host_install(&cfg) != ESP_OK)
    {
        RG_LOGE("USB host install failed, keyboard disabled");
        return;
    }
    xTaskCreate(host_task, "usb_host", 3072, NULL, 5, NULL);
    xTaskCreate(client_task, "usb_kbd", 4096, NULL, 4, NULL);
    RG_LOGI("USB keyboard support started");
}

#else

typedef int rg_usb_kbd_disabled; // keep the file non-empty when USB keyboard support is off

#endif
