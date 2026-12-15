#include "rg_system.h"
#include "rg_input.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifdef ESP_PLATFORM
#include <driver/gpio.h>
#include <driver/adc.h>
// This is a lazy way to silence deprecation notices on some esp-idf versions...
// This hardcoded value is the first thing to check if something stops working!
#define ADC_ATTEN_DB_11 3
#include <rom/ets_sys.h>

#define PSX_DATA_PIN 15 // Shared with Sega Pin 1 (Up / Z)
#define PSX_CMD_PIN  16 // Shared with Sega Pin 2 (Down / Y)
#define PSX_ATT_PIN  17 // Shared with Sega Pin 3 (Left / X)
#define PSX_CLK_PIN  18 // Shared with Sega Pin 4 (Right / Mode)

#define SEGA_BA_PIN  7  // Sega Pin 6 (Orange - B / A)
#define SEGA_SEL_PIN 5  // Sega Pin 7 (Red - SELECT Mux)
#define SEGA_CS_PIN  6  // Sega Pin 9 (Grey - C / Start)

static void psx_set_pin_modes(void)
{
    gpio_set_direction(PSX_DATA_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(PSX_DATA_PIN, GPIO_PULLUP_ONLY);
    gpio_set_direction(PSX_CMD_PIN, GPIO_MODE_OUTPUT);
    gpio_set_direction(PSX_ATT_PIN, GPIO_MODE_OUTPUT);
    gpio_set_direction(PSX_CLK_PIN, GPIO_MODE_OUTPUT);

    gpio_set_level(PSX_ATT_PIN, 1);
    gpio_set_level(PSX_CLK_PIN, 1);
    gpio_set_level(PSX_CMD_PIN, 1);

    gpio_set_direction(SEGA_BA_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(SEGA_BA_PIN, GPIO_PULLUP_ONLY);
    gpio_set_direction(SEGA_CS_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(SEGA_CS_PIN, GPIO_PULLUP_ONLY);
    gpio_set_direction(SEGA_SEL_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(SEGA_SEL_PIN, GPIO_PULLUP_ONLY);
}

static void sega_set_pin_modes(void)
{
    gpio_set_direction(PSX_DATA_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(PSX_DATA_PIN, GPIO_PULLUP_ONLY);
    gpio_set_direction(PSX_CMD_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(PSX_CMD_PIN, GPIO_PULLUP_ONLY);
    gpio_set_direction(PSX_ATT_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(PSX_ATT_PIN, GPIO_PULLUP_ONLY);
    gpio_set_direction(PSX_CLK_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(PSX_CLK_PIN, GPIO_PULLUP_ONLY);

    gpio_set_direction(SEGA_BA_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(SEGA_BA_PIN, GPIO_PULLUP_ONLY);
    gpio_set_direction(SEGA_CS_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(SEGA_CS_PIN, GPIO_PULLUP_ONLY);

    gpio_set_direction(SEGA_SEL_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(SEGA_SEL_PIN, 1);
}

static uint8_t psx_transfer(uint8_t cmd)
{
    uint8_t data = 0;
    for (int i = 0; i < 8; i++)
    {
        gpio_set_level(PSX_CMD_PIN, (cmd >> i) & 1);
        gpio_set_level(PSX_CLK_PIN, 0);
        ets_delay_us(8);
        if (gpio_get_level(PSX_DATA_PIN))
            data |= (1 << i);
        gpio_set_level(PSX_CLK_PIN, 1);
        ets_delay_us(8);
    }
    ets_delay_us(15);
    return data;
}

static bool sega_try_read(uint32_t *out_state)
{
    sega_set_pin_modes();

    gpio_set_level(SEGA_SEL_PIN, 1);
    ets_delay_us(20);
    bool up1    = !gpio_get_level(PSX_DATA_PIN);
    bool down1  = !gpio_get_level(PSX_CMD_PIN);
    bool left1  = !gpio_get_level(PSX_ATT_PIN);
    bool right1 = !gpio_get_level(PSX_CLK_PIN);
    bool btnB   = !gpio_get_level(SEGA_BA_PIN);
    bool btnC   = !gpio_get_level(SEGA_CS_PIN);

    gpio_set_level(SEGA_SEL_PIN, 0);
    ets_delay_us(20);
    bool left0  = !gpio_get_level(PSX_ATT_PIN);
    bool right0 = !gpio_get_level(PSX_CLK_PIN);
    bool btnA   = !gpio_get_level(SEGA_BA_PIN);
    bool start  = !gpio_get_level(SEGA_CS_PIN);

    if (!(left0 && right0))
        return false;

    gpio_set_level(SEGA_SEL_PIN, 1); ets_delay_us(15);
    gpio_set_level(SEGA_SEL_PIN, 0); ets_delay_us(15);
    gpio_set_level(SEGA_SEL_PIN, 1); ets_delay_us(15);
    gpio_set_level(SEGA_SEL_PIN, 0); ets_delay_us(15);
    bool is_6btn = (!gpio_get_level(PSX_DATA_PIN) && !gpio_get_level(PSX_CMD_PIN));

    gpio_set_level(SEGA_SEL_PIN, 1);
    ets_delay_us(15);
    bool btnZ = false, btnY = false, btnX = false, mode = false;
    if (is_6btn)
    {
        btnZ = !gpio_get_level(PSX_DATA_PIN);
        btnY = !gpio_get_level(PSX_CMD_PIN);
        btnX = !gpio_get_level(PSX_ATT_PIN);
        mode = !gpio_get_level(PSX_CLK_PIN);
    }

    uint32_t state = 0;
    if (up1)    state |= RG_KEY_UP;
    if (down1)  state |= RG_KEY_DOWN;
    if (left1)  state |= RG_KEY_LEFT;
    if (right1) state |= RG_KEY_RIGHT;

    if (btnA)   state |= RG_KEY_B;
    if (btnB)   state |= RG_KEY_A;
    if (btnY)   state |= RG_KEY_Y;
    if (btnX)   state |= RG_KEY_X;
    if (btnZ)   state |= RG_KEY_L;
    if (btnC)   state |= RG_KEY_R;
    if (start)  state |= RG_KEY_START;
    if (mode)   state |= RG_KEY_SELECT;

    if (start && mode)
        state |= RG_KEY_MENU;

    *out_state = state;
    return true;
}
static uint32_t psx_read_gamepad(void)
{
    static bool initialized = false;
    static uint32_t last_valid_state = 0;
    static uint8_t miss_count = 0;

    if (!initialized)
    {
        gpio_reset_pin(PSX_DATA_PIN);
        gpio_reset_pin(PSX_CMD_PIN);
        gpio_reset_pin(PSX_ATT_PIN);
        gpio_reset_pin(PSX_CLK_PIN);
        gpio_reset_pin(SEGA_BA_PIN);
        gpio_reset_pin(SEGA_SEL_PIN);
        gpio_reset_pin(SEGA_CS_PIN);
        psx_set_pin_modes();
        initialized = true;
    }

    psx_set_pin_modes();
    ets_delay_us(15);

    uint8_t rx[9] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

    gpio_set_level(PSX_ATT_PIN, 0);
    ets_delay_us(15);

    rx[0] = psx_transfer(0x01);
    rx[1] = psx_transfer(0x42);
    rx[2] = psx_transfer(0x00);

    // Accept both Digital (0x41) and Analog (0x73) valid responses
    bool valid = (rx[2] == 0x5A) && (rx[1] == 0x41 || rx[1] == 0x73);

    if (valid)
    {
        rx[3] = psx_transfer(0x00);
        rx[4] = psx_transfer(0x00);
        if (rx[1] == 0x73)
        {
            rx[5] = psx_transfer(0x00);
            rx[6] = psx_transfer(0x00);
            rx[7] = psx_transfer(0x00);
            rx[8] = psx_transfer(0x00);
        }
    }

    gpio_set_level(PSX_ATT_PIN, 1);

    if (!valid)
    {
        uint32_t sega_state = 0;
        if (sega_try_read(&sega_state))
        {
            miss_count = 0;
            last_valid_state = sega_state;
            return sega_state;
        }

        // Hold last button state across brief glitches instead of stuttering
        if (++miss_count <= 4)
            return last_valid_state;
        last_valid_state = 0;
        return 0;
    }

    miss_count = 0;
    uint32_t state = 0;

    // Digital D-Pad, Start, Select
    if (!(rx[3] & (1 << 0))) state |= RG_KEY_SELECT;
    if (!(rx[3] & (1 << 3))) state |= RG_KEY_START;
    if (!(rx[3] & (1 << 4))) state |= RG_KEY_UP;
    if (!(rx[3] & (1 << 5))) state |= RG_KEY_RIGHT;
    if (!(rx[3] & (1 << 6))) state |= RG_KEY_DOWN;
    if (!(rx[3] & (1 << 7))) state |= RG_KEY_LEFT;

    // Face & Shoulder Buttons
    if (!(rx[4] & (1 << 0))) state |= RG_KEY_MENU;   // L2 -> Retro-Go Menu
    if (!(rx[4] & (1 << 1))) state |= RG_KEY_OPTION; // R2 -> Retro-Go Option
    if (!(rx[4] & (1 << 2))) state |= RG_KEY_L;      // L1 -> L
    if (!(rx[4] & (1 << 3))) state |= RG_KEY_R;      // R1 -> R
    if (!(rx[4] & (1 << 4))) state |= RG_KEY_X;      // Triangle -> X
    if (!(rx[4] & (1 << 5))) state |= RG_KEY_A;      // Circle -> A
    if (!(rx[4] & (1 << 6))) state |= RG_KEY_B;      // Cross -> B
    if (!(rx[4] & (1 << 7))) state |= RG_KEY_Y;      // Square -> Y

    // Dual Analog Sticks (when ANALOG red LED is lit)
    if (rx[1] == 0x73)
    {
        // Left Stick: Walk Up/Down & Move Left/Right (works in SMW, SMB1, AND Doom)
        if (rx[8] < 70)  state |= RG_KEY_UP;
        if (rx[8] > 185) state |= RG_KEY_DOWN;
        if (rx[7] < 70)  state |= RG_KEY_LEFT;
        if (rx[7] > 185) state |= RG_KEY_RIGHT;

        // Right Stick: Turn Camera Left/Right in Doom (also works as Left/Right)
        if (rx[5] < 70)  state |= RG_KEY_LEFT;
        if (rx[5] > 185) state |= RG_KEY_RIGHT;
    }

    last_valid_state = state;
    return state;
}
#else
#include <SDL2/SDL.h>
#endif

#if RG_BATTERY_DRIVER == 1
#include <esp_adc_cal.h>
static esp_adc_cal_characteristics_t adc_chars;
#endif

#ifdef RG_GAMEPAD_ADC_MAP
static rg_keymap_adc_t keymap_adc[] = RG_GAMEPAD_ADC_MAP;
#endif
#ifdef RG_GAMEPAD_GPIO_MAP
static rg_keymap_gpio_t keymap_gpio[] = RG_GAMEPAD_GPIO_MAP;
#endif
#ifdef RG_GAMEPAD_I2C_MAP
static rg_keymap_i2c_t keymap_i2c[] = RG_GAMEPAD_I2C_MAP;
#endif
#ifdef RG_GAMEPAD_KBD_MAP
static rg_keymap_kbd_t keymap_kbd[] = RG_GAMEPAD_KBD_MAP;
#endif
#ifdef RG_GAMEPAD_SERIAL_MAP
static rg_keymap_serial_t keymap_serial[] = RG_GAMEPAD_SERIAL_MAP;
#endif
#ifdef RG_GAMEPAD_VIRT_MAP
static rg_keymap_virt_t keymap_virt[] = RG_GAMEPAD_VIRT_MAP;
#endif
static bool input_task_running = false;
static uint32_t gamepad_state = -1; // _Atomic
static uint32_t gamepad_mapped = 0;
static rg_battery_t battery_state = {0};

#define UPDATE_GLOBAL_MAP(keymap)                 \
    for (size_t i = 0; i < RG_COUNT(keymap); ++i) \
        gamepad_mapped |= keymap[i].key;          \

#ifdef ESP_PLATFORM
static inline int adc_get_raw(adc_unit_t unit, adc_channel_t channel)
{
    if (unit == ADC_UNIT_1)
    {
        return adc1_get_raw(channel);
    }
    else if (unit == ADC_UNIT_2)
    {
        int adc_raw_value = -1;
        if (adc2_get_raw(channel, ADC_WIDTH_MAX - 1, &adc_raw_value) != ESP_OK)
            RG_LOGE("ADC2 reading failed, this can happen while wifi is active.");
        return adc_raw_value;
    }
    RG_LOGE("Invalid ADC unit %d", (int)unit);
    return -1;
}
#endif
bool rg_input_read_battery_raw(rg_battery_t *out)
{
    uint32_t raw_value = 0;
    bool present = true;
    bool charging = false;

#if RG_BATTERY_DRIVER == 1 /* ADC */
    for (int i = 0; i < 4; ++i)
    {
        int value = adc_get_raw(RG_BATTERY_ADC_UNIT, RG_BATTERY_ADC_CHANNEL);
        if (value < 0)
            return false;
        raw_value += esp_adc_cal_raw_to_voltage(value, &adc_chars);
    }
    raw_value /= 4;
#elif RG_BATTERY_DRIVER == 2 /* I2C */
    uint8_t data[5];
    if (!rg_i2c_read(0x20, -1, &data, 5))
        return false;
    raw_value = data[4];
    charging = data[4] == 255;
#else
    return false;
#endif

    if (!out)
        return true;

    *out = (rg_battery_t){
        .level = RG_MAX(0.f, RG_MIN(100.f, RG_BATTERY_CALC_PERCENT(raw_value))),
        .volts = RG_BATTERY_CALC_VOLTAGE(raw_value),
        .present = present,
        .charging = charging,
    };
    return true;
}

bool rg_input_read_gamepad_raw(uint32_t *out)
{
    uint32_t state = 0;
#ifdef ESP_PLATFORM
    state |= psx_read_gamepad();
#endif

#if defined(RG_GAMEPAD_ADC_MAP)
    static int old_adc_values[RG_COUNT(keymap_adc)];
    for (size_t i = 0; i < RG_COUNT(keymap_adc); ++i)
    {
        const rg_keymap_adc_t *mapping = &keymap_adc[i];
        int value = adc_get_raw(mapping->unit, mapping->channel);
        if (value >= mapping->min && value <= mapping->max)
        {
            if (abs(old_adc_values[i] - value) < RG_GAMEPAD_ADC_FILTER_WINDOW)
                state |= mapping->key;
            // else
            //     RG_LOGD("Rejected input: %d", old_adc_values[i] - value);
            old_adc_values[i] = value;
        }
    }
#endif

#if defined(RG_GAMEPAD_GPIO_MAP)
    for (size_t i = 0; i < RG_COUNT(keymap_gpio); ++i)
    {
        const rg_keymap_gpio_t *mapping = &keymap_gpio[i];
        if (gpio_get_level(mapping->num) == mapping->level)
            state |= mapping->key;
    }
#endif

#if defined(RG_GAMEPAD_I2C_MAP)
    uint32_t buttons = 0;
#if defined(RG_I2C_GPIO_DRIVER)
    int data0 = rg_i2c_gpio_read_port(0), data1 = rg_i2c_gpio_read_port(1);
    if (data0 > -1) // && data1 > -1)
    {
        buttons = (data1 << 8) | (data0);
#elif defined(RG_TARGET_T_DECK_PLUS)
    uint8_t data[5];
    if (rg_i2c_read(T_DECK_KBD_ADDRESS, -1, &data, 5))
    {
        buttons = ((data[0] << 25) | (data[1] << 18) | (data[2] << 11) | ((data[3] & 0xF8) << 4) | (data[4]));
#else
    uint8_t data[5];
    if (rg_i2c_read(RG_I2C_GPIO_ADDR, -1, &data, 5))
    {
        buttons = (data[2] << 8) | (data[1]);
#endif
        for (size_t i = 0; i < RG_COUNT(keymap_i2c); ++i)
        {
            const rg_keymap_i2c_t *mapping = &keymap_i2c[i];
            if (((buttons >> mapping->num) & 1) == mapping->level)
                state |= mapping->key;
        }
    }
#endif

#if defined(RG_GAMEPAD_KBD_MAP)
#ifdef RG_TARGET_SDL2
    int numkeys = 0;
    const uint8_t *keys = SDL_GetKeyboardState(&numkeys);
    for (size_t i = 0; i < RG_COUNT(keymap_kbd); ++i)
    {
        const rg_keymap_kbd_t *mapping = &keymap_kbd[i];
        if (mapping->src < 0 || mapping->src >= numkeys)
            continue;
        if (keys[mapping->src])
            state |= mapping->key;
    }
#else
#warning "not implemented"
#endif
#endif

#if defined(RG_GAMEPAD_SERIAL_MAP)
    gpio_set_level(RG_GPIO_GAMEPAD_LATCH, 0);
    rg_usleep(5);
    gpio_set_level(RG_GPIO_GAMEPAD_LATCH, 1);
    rg_usleep(1);
    uint32_t buttons = 0;
    for (int i = 0; i < 16; i++)
    {
        buttons |= gpio_get_level(RG_GPIO_GAMEPAD_DATA) << (15 - i);
        gpio_set_level(RG_GPIO_GAMEPAD_CLOCK, 0);
        rg_usleep(1);
        gpio_set_level(RG_GPIO_GAMEPAD_CLOCK, 1);
        rg_usleep(1);
    }
    for (size_t i = 0; i < RG_COUNT(keymap_serial); ++i)
    {
        const rg_keymap_serial_t *mapping = &keymap_serial[i];
        if (((buttons >> mapping->num) & 1) == mapping->level)
            state |= mapping->key;
    }
#endif

#if defined(RG_GAMEPAD_VIRT_MAP)
    for (size_t i = 0; i < RG_COUNT(keymap_virt); ++i)
    {
        if (state == keymap_virt[i].src)
            state = keymap_virt[i].key;
    }
#endif

    if (out)
        *out = state;
    return true;
}
static void input_task(void *arg)
{
    uint8_t debounce[RG_KEY_COUNT];
    uint32_t local_gamepad_state = 0;
    uint32_t state;
    int64_t next_battery_update = 0;

    memset(debounce, 0xFF, sizeof(debounce));
    input_task_running = true;

    while (input_task_running)
    {
        if (rg_input_read_gamepad_raw(&state))
        {
            for (int i = 0; i < RG_KEY_COUNT; ++i)
            {
                uint32_t val = ((debounce[i] << 1) | ((state >> i) & 1));
                debounce[i] = val & 0xFF;

                if ((val & ((1 << RG_GAMEPAD_DEBOUNCE_PRESS) - 1)) == ((1 << RG_GAMEPAD_DEBOUNCE_PRESS) - 1))
                {
                    local_gamepad_state |= (1 << i);
                }
                else if ((val & ((1 << RG_GAMEPAD_DEBOUNCE_RELEASE) - 1)) == 0)
                {
                    local_gamepad_state &= ~(1 << i);
                }
            }
            gamepad_state = local_gamepad_state;
        }

        if (rg_system_timer() >= next_battery_update)
        {
            rg_battery_t temp = {0};
            if (rg_input_read_battery_raw(&temp))
            {
                if (fabsf(battery_state.level - temp.level) < RG_BATTERY_UPDATE_THRESHOLD)
                    temp.level = battery_state.level;
                if (fabsf(battery_state.volts - temp.volts) < RG_BATTERY_UPDATE_THRESHOLD_VOLT)
                    temp.volts = battery_state.volts;
            }
            battery_state = temp;
            next_battery_update = rg_system_timer() + 2 * 1000000;
        }

        rg_task_delay(10);
    }

    input_task_running = false;
    gamepad_state = -1;
}

void rg_input_init(void)
{
    RG_ASSERT(!input_task_running, "Input already initialized!");
#ifdef ESP_PLATFORM
    gamepad_mapped |= RG_KEY_UP | RG_KEY_RIGHT | RG_KEY_DOWN | RG_KEY_LEFT |
                      RG_KEY_SELECT | RG_KEY_START | RG_KEY_MENU | RG_KEY_OPTION |
                      RG_KEY_A | RG_KEY_B | RG_KEY_X | RG_KEY_Y | RG_KEY_L | RG_KEY_R;
#endif

#if defined(RG_GAMEPAD_ADC_MAP)
    RG_LOGI("Initializing ADC gamepad driver...");
    adc1_config_width(ADC_WIDTH_MAX - 1);
    for (size_t i = 0; i < RG_COUNT(keymap_adc); ++i)
    {
        const rg_keymap_adc_t *mapping = &keymap_adc[i];
        if (mapping->unit == ADC_UNIT_1)
            adc1_config_channel_atten(mapping->channel, mapping->atten);
        else if (mapping->unit == ADC_UNIT_2)
            adc2_config_channel_atten(mapping->channel, mapping->atten);
        else
            RG_LOGE("Invalid ADC unit %d!", (int)mapping->unit);
    }
    UPDATE_GLOBAL_MAP(keymap_adc);
#endif
#if defined(RG_GAMEPAD_GPIO_MAP)
    RG_LOGI("Initializing GPIO gamepad driver...");
    for (size_t i = 0; i < RG_COUNT(keymap_gpio); ++i)
    {
        const rg_keymap_gpio_t *mapping = &keymap_gpio[i];
        gpio_set_direction(mapping->num, GPIO_MODE_INPUT);
        if (mapping->pullup && mapping->pulldown)
            gpio_set_pull_mode(mapping->num, GPIO_PULLUP_PULLDOWN);
        else if (mapping->pullup || mapping->pulldown)
            gpio_set_pull_mode(mapping->num, mapping->pullup ? GPIO_PULLUP_ONLY : GPIO_PULLDOWN_ONLY);
        else
            gpio_set_pull_mode(mapping->num, GPIO_FLOATING);
    }
    UPDATE_GLOBAL_MAP(keymap_gpio);
#endif

#if defined(RG_GAMEPAD_I2C_MAP)
    RG_LOGI("Initializing I2C gamepad driver...");
    rg_i2c_init();
#if defined(RG_I2C_GPIO_DRIVER)
    for (size_t i = 0; i < RG_COUNT(keymap_i2c); ++i)
    {
        const rg_keymap_i2c_t *mapping = &keymap_i2c[i];
        if (mapping->pullup)
            rg_i2c_gpio_set_direction(mapping->num, RG_GPIO_INPUT_PULLUP);
        else
            rg_i2c_gpio_set_direction(mapping->num, RG_GPIO_INPUT);
    }
#elif defined(RG_TARGET_T_DECK_PLUS)
    rg_i2c_write_byte(T_DECK_KBD_ADDRESS, -1, T_DECK_KBD_MODE_RAW_CMD);
#endif
    UPDATE_GLOBAL_MAP(keymap_i2c);
#endif

#if defined(RG_GAMEPAD_KBD_MAP)
    RG_LOGI("Initializing KBD gamepad driver...");
    UPDATE_GLOBAL_MAP(keymap_kbd);
#endif

#if defined(RG_GAMEPAD_SERIAL_MAP)
    RG_LOGI("Initializing SERIAL gamepad driver...");
    gpio_set_direction(RG_GPIO_GAMEPAD_CLOCK, GPIO_MODE_OUTPUT);
    gpio_set_direction(RG_GPIO_GAMEPAD_LATCH, GPIO_MODE_OUTPUT);
    gpio_set_direction(RG_GPIO_GAMEPAD_DATA, GPIO_MODE_INPUT);
    gpio_set_level(RG_GPIO_GAMEPAD_LATCH, 0);
    gpio_set_level(RG_GPIO_GAMEPAD_CLOCK, 1);
    UPDATE_GLOBAL_MAP(keymap_serial);
#endif
#if RG_BATTERY_DRIVER == 1
    // ADC battery driver initialization (ADC1/ADC2 setup)
    // ...
#endif
    // Raw gamepad reading and task creation
    // ...
}

// Deinitialization, state checks, reading functions, and key name mappings follow.
// (Includes rg_input_deinit, rg_input_key_is_present, rg_input_read_gamepad, rg_input_key_is_pressed, rg_input_wait_for_key, rg_input_read_battery, and rg_input_get_key_name)
