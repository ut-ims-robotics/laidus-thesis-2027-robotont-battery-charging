#include <avr/io.h>
#include <avr/pgmspace.h>
#include <avr/wdt.h>
#include <util/delay.h>
#include <stdint.h>
#include <stdbool.h>

#define BQ_ADDR                 0x6Au
#define STUSB_ADDR              0x28u
#define STUSB_PORT_STATUS_1     0x0Eu
#define REG_ICHG                0x02u
#define REG_VREG                0x04u
#define REG_IINDPM              0x06u
#define REG_TIMER               0x11u
#define REG_CHG_CTRL1           0x12u
#define REG_CHG_CTRL2           0x13u
#define REG_CHG_CTRL3           0x14u
#define REG_CONVERTER_CTRL1     0x16u
#define REG_PIN_STATUS1         0x1Bu
#define REG_PIN_STATUS2         0x1Cu
#define REG_STATUS1             0x1Du
#define REG_STATUS2             0x1Eu
#define REG_FAULT               0x1Fu
#define REG_PART_INFO           0x26u

#define CHARGE_VOLTAGE_MV       21000u
#define CHARGE_CURRENT_20V_MA   2500u
#define INPUT_CURRENT_20V_MA    3000u
#define CHARGE_CURRENT_15V_MA   2500u
#define INPUT_CURRENT_15V_MA    3000u
#define USB_PD_15V_MIN_MV       14000u
#define USB_PD_15V_MAX_MV       16000u
#define USB_PD_20V_MIN_MV       19000u
#define USB_PD_20V_MAX_MV       21000u
#define DC_INPUT_MIN_MV         14000u
#define DC_20V_PROFILE_MIN_MV   19000u
#define INPUT_ADC_REFERENCE_MV  3300u
#define INPUT_DIVIDER_TOP_KOHM  100u
#define INPUT_DIVIDER_BOT_KOHM  18u

/* Robotont mainboard power-source selection feedback and external-input ADC. */
#define PWR_SRC_DDR             DDRB
#define PWR_SRC_PORT            PORTB
#define PWR_SRC_INPUT           PINB
#define PWR_SRC_PIN             PB7
#define INPUT_SENSE_PIN         PC1
#define INPUT_SENSE_ADC_CHANNEL 1u

typedef enum {
    INPUT_NONE,
    INPUT_USB_15V,
    INPUT_USB_20V,
    INPUT_DC
} input_source_t;

typedef struct {
    input_source_t source;
    uint16_t charge_limit_ma;
    uint16_t input_limit_ma;
    uint16_t voltage_mv;
} input_profile_t;

/* PD4 drives the active-low BQ25690 CE pin. */
#define CE_DDR  DDRD
#define CE_PORT PORTD
#define CE_PIN  PD4

/* PB4/MISO is a 9600-baud diagnostic TX after ISP programming finishes. */
#define LOG_DDR  DDRB
#define LOG_PORT PORTB
#define LOG_PIN  PB4

/* Makita LXT yellow connector: PD7 enable and PB0 1-Wire data. */
#define BAT_EN_DDR  DDRD
#define BAT_EN_PORT PORTD
#define BAT_EN_PIN  PD7
#define BAT_DATA_DDR  DDRB
#define BAT_DATA_PORT PORTB
#define BAT_DATA_INPUT PINB
#define BAT_DATA_PIN  PB0

typedef struct {
    bool valid;
    bool safe;
    bool status_valid;
    bool locked;
    bool cell_failure;
    uint8_t failure_code;
    uint8_t status_flags;
    uint8_t overdischarge;
    uint8_t overload;
    uint16_t cycles;
    int16_t temp_deci_c;
    uint16_t pack_mv;
    uint16_t cell_mv[5];
} battery_telemetry_t;

static void charge_disable(void)
{
    CE_PORT |= _BV(CE_PIN);
    CE_DDR |= _BV(CE_PIN);
}

static void charge_enable(void)
{
    CE_PORT &= (uint8_t)~_BV(CE_PIN);
    CE_DDR |= _BV(CE_PIN);
}

static void uart_tx_byte(uint8_t value)
{
    LOG_PORT &= (uint8_t)~_BV(LOG_PIN);
    /* GPIO/loop instructions add about 10 us at 1 MHz. */
    _delay_us(94);
    for (uint8_t i = 0; i < 8; ++i) {
        if (value & 1u) LOG_PORT |= _BV(LOG_PIN);
        else LOG_PORT &= (uint8_t)~_BV(LOG_PIN);
        value >>= 1;
        _delay_us(94);
    }
    LOG_PORT |= _BV(LOG_PIN);
    _delay_us(94);
}

static void log_pgm(const char *s)
{
    char c;
    while ((c = (char)pgm_read_byte(s++)) != 0) uart_tx_byte((uint8_t)c);
}

#define LOG(s) log_pgm(PSTR(s))

static void log_u16(uint16_t value)
{
    char buf[6];
    uint8_t n = 0;
    do {
        buf[n++] = (char)('0' + (value % 10u));
        value /= 10u;
    } while (value != 0u);
    while (n != 0u) uart_tx_byte((uint8_t)buf[--n]);
}

static void log_i16(int16_t value)
{
    if (value < 0) {
        uart_tx_byte('-');
        value = (int16_t)-value;
    }
    log_u16((uint16_t)value);
}

static void ow_low(void)
{
    BAT_DATA_PORT &= (uint8_t)~_BV(BAT_DATA_PIN);
    BAT_DATA_DDR |= _BV(BAT_DATA_PIN);
}

static void ow_release(void)
{
    BAT_DATA_DDR &= (uint8_t)~_BV(BAT_DATA_PIN);
    BAT_DATA_PORT &= (uint8_t)~_BV(BAT_DATA_PIN);
}

static bool ow_reset(void)
{
    ow_low();
    _delay_us(500);
    ow_release();
    _delay_us(70);
    const bool present = !(BAT_DATA_INPUT & _BV(BAT_DATA_PIN));
    _delay_us(410);
    return present;
}

static void ow_write_bit(bool bit)
{
    ow_low();
    if (bit) {
        _delay_us(6);
        ow_release();
        _delay_us(64);
    } else {
        _delay_us(60);
        ow_release();
        _delay_us(10);
    }
}

static bool ow_read_bit(void)
{
    ow_low();
    _delay_us(6);
    ow_release();
    _delay_us(9);
    const bool bit = (BAT_DATA_INPUT & _BV(BAT_DATA_PIN)) != 0;
    _delay_us(55);
    return bit;
}

static void ow_write_byte(uint8_t value)
{
    for (uint8_t i = 0; i < 8; ++i) {
        ow_write_bit((value & 1u) != 0);
        value >>= 1;
    }
}

static uint8_t ow_read_byte(void)
{
    uint8_t value = 0;
    for (uint8_t i = 0; i < 8; ++i) if (ow_read_bit()) value |= _BV(i);
    return value;
}

static bool makita_command(const uint8_t *command, uint8_t command_length,
                           uint8_t *response, uint8_t response_length)
{
    if (!ow_reset()) return false;
    for (uint8_t i = 0; i < command_length; ++i) ow_write_byte(command[i]);
    for (uint8_t i = 0; i < response_length; ++i) response[i] = ow_read_byte();
    return true;
}

/* Commands used by Makita's charger start with Read ROM (0x33), consume the
   eight-byte ROM ID, and then send the actual command in the same session. */
static bool makita_rom_command(const uint8_t *command, uint8_t command_length,
                               uint8_t response_length)
{
    if (!ow_reset()) return false;
    _delay_us(310);
    ow_write_byte(0x33u);
    for (uint8_t i = 0u; i < 8u; ++i) (void)ow_read_byte();
    for (uint8_t i = 0u; i < command_length; ++i) ow_write_byte(command[i]);
    for (uint8_t i = 0u; i < response_length; ++i) (void)ow_read_byte();
    return true;
}

/* Clear the BMS' volatile protection/error latch using the charger sequence
   documented and tested by the OBI/PocketOBI projects. This does not write or
   repair the battery's EEPROM frame. */
static bool makita_clear_protection_latch(void)
{
    static const uint8_t enter_testmode[] = {0xD9u, 0x96u, 0xA5u};
    static const uint8_t reset_errors[] = {0xDAu, 0x04u};
    static const uint8_t exit_testmode[] = {0xCCu, 0xD9u, 0xFFu, 0xFFu};
    static const uint8_t charger_handshake[] = {0xF0u, 0x00u};
    uint8_t response;

    BAT_EN_PORT &= (uint8_t)~_BV(BAT_EN_PIN);
    _delay_ms(100);
    BAT_EN_PORT |= _BV(BAT_EN_PIN);
    _delay_ms(400);

    const bool entered = makita_rom_command(enter_testmode, sizeof enter_testmode, 1u);
    _delay_ms(50);
    const bool reset = entered && makita_rom_command(reset_errors, sizeof reset_errors, 1u);
    _delay_ms(50);
    const bool exited = makita_command(exit_testmode, sizeof exit_testmode, &response, 1u);

    BAT_EN_PORT &= (uint8_t)~_BV(BAT_EN_PIN);
    _delay_ms(200);
    BAT_EN_PORT |= _BV(BAT_EN_PIN);
    _delay_ms(500);

    /* The genuine charger reads this ROM-addressed frame. Besides returning
       the message it advances the pack's charger-handshake state. Clock the
       complete response, then power-cycle ENABLE once more. */
    const bool handshake = entered && reset && exited &&
        makita_rom_command(charger_handshake, sizeof charger_handshake, 32u);
    BAT_EN_PORT &= (uint8_t)~_BV(BAT_EN_PIN);
    _delay_ms(200);
    BAT_EN_PORT |= _BV(BAT_EN_PIN);
    _delay_ms(500);
    return handshake;
}

static uint16_t read_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint8_t frame_nybble(const uint8_t *frame, uint8_t index)
{
    const uint8_t value = frame[index >> 1];
    return (index & 1u) ? (value >> 4) : (value & 0x0Fu);
}

static uint8_t frame_checksum(const uint8_t *frame, uint8_t first, uint8_t last)
{
    uint16_t sum = 0u;
    for (uint8_t i = first; i <= last; ++i) sum += frame_nybble(frame, i);
    if (sum > 0xFFu) sum = 0xFFu;
    return (uint8_t)sum & 0x0Fu;
}

static void makita_read_status(battery_telemetry_t *battery)
{
    static const uint8_t command[] = {0xCCu, 0xAAu, 0x00u};
    uint8_t frame[32];
    battery->status_valid = makita_command(command, sizeof command, frame, sizeof frame);
    if (!battery->status_valid) return;

    battery->failure_code = frame_nybble(frame, 40u);
    battery->status_flags = frame[17];
    battery->cell_failure = (frame_nybble(frame, 44u) & 0x04u) != 0u;
    battery->overdischarge = (uint8_t)((frame_nybble(frame, 48u) << 4) |
                                       frame_nybble(frame, 49u));
    battery->overload = (uint8_t)((frame_nybble(frame, 50u) << 4) |
                                  frame_nybble(frame, 51u));
    battery->cycles = (uint16_t)(((uint16_t)(frame_nybble(frame, 52u) & 1u) << 12) |
                                 ((uint16_t)frame_nybble(frame, 53u) << 8) |
                                 ((uint16_t)frame_nybble(frame, 54u) << 4) |
                                 frame_nybble(frame, 55u));
    battery->locked = (frame_nybble(frame, 41u) != frame_checksum(frame, 0u, 15u)) ||
                      (frame_nybble(frame, 42u) != frame_checksum(frame, 16u, 31u)) ||
                      (frame_nybble(frame, 43u) != frame_checksum(frame, 32u, 40u)) ||
                      (frame_nybble(frame, 34u) != 0u) ||
                      (frame[20] == 0xFFu && frame[21] == 0xFFu);
}

static bool makita_read_type023(battery_telemetry_t *battery)
{
    static const uint8_t temp_command[] = {0xCCu, 0xD7u, 0x0Eu, 0x00u, 0x02u};
    static const uint8_t voltage_command[] = {0xCCu, 0xD7u, 0x00u, 0x00u, 0x0Cu};
    uint8_t temp[3], voltage[13];

    if (!makita_command(temp_command, sizeof temp_command, temp, sizeof temp) || temp[2] != 0x06u)
        return false;
    if (!makita_command(voltage_command, sizeof voltage_command, voltage, sizeof voltage) ||
        voltage[12] != 0x06u) return false;

    battery->temp_deci_c = (int16_t)read_le16(temp) - 2732;
    battery->pack_mv = read_le16(voltage);
    for (uint8_t i = 0; i < 5; ++i) battery->cell_mv[i] = read_le16(&voltage[2u + 2u * i]);
    return true;
}

static bool makita_read_type5(battery_telemetry_t *battery)
{
    static const uint8_t temp_command[] = {0xCCu, 0x52u};
    uint8_t response[2];
    if (!makita_command(temp_command, sizeof temp_command, response, sizeof response)) return false;
    battery->temp_deci_c = (int16_t)read_le16(response) - 2732;
    battery->pack_mv = 0;
    for (uint8_t i = 0; i < 5; ++i) {
        const uint8_t command = (uint8_t)(0x31u + i);
        if (!makita_command(&command, 1u, response, sizeof response)) return false;
        battery->cell_mv[i] = read_le16(response);
        battery->pack_mv = (uint16_t)(battery->pack_mv + battery->cell_mv[i]);
    }
    return true;
}

static bool battery_values_safe(const battery_telemetry_t *battery)
{
    if (battery->temp_deci_c < 50 || battery->temp_deci_c > 450) return false;
    if (battery->pack_mv < 12500u || battery->pack_mv > 21000u) return false;
    for (uint8_t i = 0; i < 5; ++i) {
        if (battery->cell_mv[i] < 2500u || battery->cell_mv[i] > 4200u) return false;
    }
    return true;
}

static bool battery_ready_for_protection_reset(const battery_telemetry_t *battery)
{
    if (!battery->safe) return false;
    uint16_t minimum = battery->cell_mv[0];
    uint16_t maximum = battery->cell_mv[0];
    for (uint8_t i = 1u; i < 5u; ++i) {
        if (battery->cell_mv[i] < minimum) minimum = battery->cell_mv[i];
        if (battery->cell_mv[i] > maximum) maximum = battery->cell_mv[i];
    }
    /* 18 V is the pack's nominal voltage, not its empty threshold.  Run the
       charger handshake after the pack reaches 16.0 V, while also requiring
       every cell to be at least 3.0 V so pack voltage cannot hide a weak cell. */
    return battery->pack_mv >= 16000u && minimum >= 3000u &&
           (uint16_t)(maximum - minimum) <= 50u;
}

static uint16_t charge_current_for_temperature(int16_t temp_deci_c)
{
    if (temp_deci_c < 50 || temp_deci_c > 450) return 0u;
    if (temp_deci_c < 350) return 3000u;
    if (temp_deci_c < 400) return 1000u;
    return 500u;
}

static void battery_read(battery_telemetry_t *battery)
{
    static uint8_t failures = 0u;
    static uint8_t protocol = 0u; /* 0 unknown, 1 type 0/2/3, 2 type 5 */
    battery->valid = false;
    battery->status_valid = false;

    BAT_EN_PORT &= (uint8_t)~_BV(BAT_EN_PIN);
    _delay_ms(150);
    BAT_EN_PORT |= _BV(BAT_EN_PIN);
    _delay_ms(100);

    if (protocol != 2u) {
        for (uint8_t attempt = 0u; attempt < 3u && !battery->valid; ++attempt) {
            battery->valid = makita_read_type023(battery);
            if (!battery->valid) _delay_ms(5);
        }
        if (battery->valid) protocol = 1u;
    }
    if (!battery->valid && protocol == 0u) {
        battery->valid = makita_read_type5(battery);
        if (battery->valid) protocol = 2u;
    }
    if (battery->valid && (battery->pack_mv < 10000u || battery->pack_mv > 22000u ||
        battery->temp_deci_c < -500 || battery->temp_deci_c > 1000)) battery->valid = false;
    if (battery->valid) makita_read_status(battery);
    battery->safe = battery->valid && battery->status_valid &&
                    battery->failure_code == 0u && !battery->locked &&
                    !battery->cell_failure &&
                    battery_values_safe(battery);
    if (battery->valid) {
        failures = 0u;
    } else if (++failures >= 3u) {
        BAT_EN_PORT &= (uint8_t)~_BV(BAT_EN_PIN);
        _delay_ms(100);
        BAT_EN_PORT |= _BV(BAT_EN_PIN);
        _delay_ms(100);
        protocol = 0u;
        failures = 0u;
    }
}

static void log_hex8(uint8_t value)
{
    static const char hex[] PROGMEM = "0123456789ABCDEF";
    uart_tx_byte((uint8_t)pgm_read_byte(&hex[value >> 4]));
    uart_tx_byte((uint8_t)pgm_read_byte(&hex[value & 0x0Fu]));
}

static bool twi_wait(void)
{
    uint16_t timeout = 30000u;
    while (!(TWCR & _BV(TWINT)) && --timeout) { }
    return timeout != 0u;
}

static uint8_t twi_status(void) { return TWSR & 0xF8u; }

static void twi_init(void)
{
    TWSR = 0u;
    TWBR = 2u;
    TWCR = _BV(TWEN);
}

static void twi_recover(void)
{
    TWCR = 0u;
    DDRC &= (uint8_t)~(_BV(PC4) | _BV(PC5));
    PORTC &= (uint8_t)~(_BV(PC4) | _BV(PC5));
    for (uint8_t i = 0; i < 9u; ++i) {
        DDRC |= _BV(PC5);
        _delay_us(10);
        DDRC &= (uint8_t)~_BV(PC5);
        _delay_us(10);
    }
    DDRC |= _BV(PC4);
    _delay_us(10);
    DDRC &= (uint8_t)~_BV(PC5);
    _delay_us(10);
    DDRC &= (uint8_t)~_BV(PC4);
    _delay_us(10);
    twi_init();
}

static void twi_stop(void)
{
    TWCR = _BV(TWINT) | _BV(TWEN) | _BV(TWSTO);
}

static bool twi_start(uint8_t address_rw)
{
    TWCR = _BV(TWINT) | _BV(TWEN) | _BV(TWSTA);
    if (!twi_wait() || (twi_status() != 0x08u && twi_status() != 0x10u)) return false;
    TWDR = address_rw;
    TWCR = _BV(TWINT) | _BV(TWEN);
    if (!twi_wait()) return false;
    return twi_status() == ((address_rw & 1u) ? 0x40u : 0x18u);
}

static bool twi_write_byte(uint8_t value)
{
    TWDR = value;
    TWCR = _BV(TWINT) | _BV(TWEN);
    return twi_wait() && twi_status() == 0x28u;
}

static bool i2c_read(uint8_t address, uint8_t reg, uint8_t *data, uint8_t length)
{
    if (!twi_start((uint8_t)(address << 1)) || !twi_write_byte(reg)) goto fail;
    if (!twi_start((uint8_t)((address << 1) | 1u))) goto fail;
    for (uint8_t i = 0; i < length; ++i) {
        TWCR = _BV(TWINT) | _BV(TWEN) | ((i + 1u < length) ? _BV(TWEA) : 0u);
        if (!twi_wait()) goto fail;
        const uint8_t expected = (i + 1u < length) ? 0x50u : 0x58u;
        if (twi_status() != expected) goto fail;
        data[i] = TWDR;
    }
    twi_stop();
    return true;
fail:
    twi_stop();
    twi_recover();
    return false;
}

static bool i2c_write(uint8_t address, uint8_t reg,
                      const uint8_t *data, uint8_t length)
{
    if (!twi_start((uint8_t)(address << 1)) || !twi_write_byte(reg)) goto fail;
    for (uint8_t i = 0; i < length; ++i)
        if (!twi_write_byte(data[i])) goto fail;
    twi_stop();
    return true;
fail:
    twi_stop();
    twi_recover();
    return false;
}

static bool bq_read(uint8_t reg, uint8_t *data, uint8_t length)
{
    return i2c_read(BQ_ADDR, reg, data, length);
}

static bool usb_pd_contract(void)
{
    uint8_t port_status;
    /* PORT_STATUS.CC_ATTACH_STATE comes directly from STUSB4500 and tells us
       that the external source is USB-C. The RDO RX/status register is not a
       reliable persistent contract-voltage register. Robotont's own V+ ADC
       validates whether the attached USB source actually reached 15 or 20 V;
       therefore 5 V attachment can never enable charging. */
    return i2c_read(STUSB_ADDR, STUSB_PORT_STATUS_1, &port_status, 1u) &&
           (port_status & _BV(0)) != 0u;
}

static bool bq_write(uint8_t reg, const uint8_t *data, uint8_t length)
{
    return i2c_write(BQ_ADDR, reg, data, length);
}

static bool bq_read8(uint8_t reg, uint8_t *value) { return bq_read(reg, value, 1u); }
static bool bq_write8(uint8_t reg, uint8_t value) { return bq_write(reg, &value, 1u); }

static bool bq_write16(uint8_t reg, uint16_t value)
{
    const uint8_t data[2] = {(uint8_t)value, (uint8_t)(value >> 8)};
    return bq_write(reg, data, 2u);
}

static bool bq_read16(uint8_t reg, uint16_t *value)
{
    uint8_t data[2];
    if (!bq_read(reg, data, 2u)) return false;
    *value = (uint16_t)data[0] | ((uint16_t)data[1] << 8);
    return true;
}

static uint16_t bq_current_ma(uint16_t value)
{
    return (uint16_t)(((value >> 4) & 0xFFu) * 20u);
}

static uint16_t bq_vreg_mv(uint16_t value)
{
    return (uint16_t)(((value >> 3) & 0x0FFFu) * 10u);
}

static bool bq_set_ichg_ma(uint16_t requested_ma)
{
    uint16_t value;
    if (!bq_write16(REG_ICHG, (uint16_t)((requested_ma / 20u) << 4)) ||
        !bq_read16(REG_ICHG, &value)) return false;
    return bq_current_ma(value) == requested_ma;
}

static bool bq_set_iindpm_ma(uint16_t requested_ma)
{
    uint16_t value;
    if (!bq_write16(REG_IINDPM, (uint16_t)((requested_ma / 20u) << 4)) ||
        !bq_read16(REG_IINDPM, &value)) return false;
    return bq_current_ma(value) == requested_ma;
}

static bool bq_iindpm_is(uint16_t expected_ma)
{
    uint16_t value;
    return bq_read16(REG_IINDPM, &value) &&
           bq_current_ma(value) == expected_ma;
}

static bool bq_update8(uint8_t reg, uint8_t clear_mask, uint8_t set_mask)
{
    uint8_t value;
    if (!bq_read8(reg, &value)) return false;
    value = (uint8_t)((value & (uint8_t)~clear_mask) | set_mask);
    return bq_write8(reg, value);
}

static bool charger_configure(void)
{
    uint8_t part, pin1, pin2;
    if (!bq_read8(REG_PART_INFO, &part) || !bq_read8(REG_PIN_STATUS1, &pin1) ||
        !bq_read8(REG_PIN_STATUS2, &pin2)) return false;

    /* Refuse to charge unless this is BQ25690 and the assembly straps say
       5 cells, 4.2 V/cell and 0.5 A. */
    if (((part >> 2) & 0x0Fu) != 1u || (pin1 & 7u) != 5u ||
        ((pin1 >> 3) & 7u) != 5u || (pin2 & 7u) != 2u) return false;

    if (!bq_update8(REG_CHG_CTRL2, _BV(5) | _BV(4) | _BV(1), _BV(2))) return false;
    if (!bq_update8(REG_TIMER, (uint8_t)(_BV(5) | _BV(4)), 0u)) return false;
    if (!bq_update8(REG_CHG_CTRL1, 0u, _BV(5))) return false;
    /* Keep BQ's relative VINDPM algorithm enabled. Robotont measures the
       external V+ rail directly on PC1, so this register is not used as a
       substitute voltage measurement. */
    if (!bq_update8(REG_CHG_CTRL3, _BV(2), _BV(5))) return false;
    /* The populated ICHG strap is a 0.5 A hardware fallback. Explicitly allow
       the register-programmed current limit to exceed that detected clamp. */
    if (!bq_update8(REG_PIN_STATUS2, 0u, _BV(3))) return false;
    /* Use the conservative 80 C junction-temperature regulation threshold. */
    if (!bq_update8(REG_CONVERTER_CTRL1, _BV(5), 0u)) return false;

    if (!bq_write16(REG_VREG, (uint16_t)((CHARGE_VOLTAGE_MV / 10u) << 3))) return false;
    if (!bq_set_ichg_ma(CHARGE_CURRENT_20V_MA)) return false;
    if (!bq_set_iindpm_ma(INPUT_CURRENT_20V_MA)) return false;
    if (!bq_update8(REG_CHG_CTRL2, _BV(4) | _BV(1), _BV(5) | _BV(2))) return false;

    /* Read back every safety-critical programmed value. Charging remains off
       when the device did not retain the requested configuration. */
    uint16_t vreg, iindpm, ichg;
    uint8_t ctrl1, ctrl2, ctrl3, timer, converter1;
    if (!bq_read16(REG_VREG, &vreg) || !bq_read16(REG_IINDPM, &iindpm) ||
        !bq_read16(REG_ICHG, &ichg) || !bq_read8(REG_PIN_STATUS2, &pin2) ||
        !bq_read8(REG_CHG_CTRL1, &ctrl1) || !bq_read8(REG_CHG_CTRL2, &ctrl2) ||
        !bq_read8(REG_CHG_CTRL3, &ctrl3) || !bq_read8(REG_TIMER, &timer) ||
        !bq_read8(REG_CONVERTER_CTRL1, &converter1)) return false;

    return bq_vreg_mv(vreg) == CHARGE_VOLTAGE_MV &&
           bq_current_ma(iindpm) == INPUT_CURRENT_20V_MA &&
           bq_current_ma(ichg) == CHARGE_CURRENT_20V_MA &&
           (pin2 & _BV(3)) != 0u && (ctrl1 & _BV(5)) != 0u &&
           (ctrl2 & (_BV(5) | _BV(4) | _BV(2) | _BV(1))) == (_BV(5) | _BV(2)) &&
           (ctrl3 & (_BV(5) | _BV(2))) == _BV(5) &&
           (timer & (_BV(5) | _BV(4))) == 0u &&
           (converter1 & _BV(5)) == 0u;
}

/* The BQ25690 can reset its registers when input power appears even though the
   always-powered MCU keeps running. Verify every persistent safety setting
   before CE can be asserted; ICHG is intentionally excluded because the
   temperature profile changes it while charging. */
static bool charger_static_configuration_valid(void)
{
    uint16_t vreg, iindpm;
    uint8_t pin2, ctrl1, ctrl2, ctrl3, timer, converter1;

    if (!bq_read16(REG_VREG, &vreg) || !bq_read16(REG_IINDPM, &iindpm) ||
        !bq_read8(REG_PIN_STATUS2, &pin2) ||
        !bq_read8(REG_CHG_CTRL1, &ctrl1) || !bq_read8(REG_CHG_CTRL2, &ctrl2) ||
        !bq_read8(REG_CHG_CTRL3, &ctrl3) || !bq_read8(REG_TIMER, &timer) ||
        !bq_read8(REG_CONVERTER_CTRL1, &converter1)) return false;

    const uint16_t iindpm_ma = bq_current_ma(iindpm);
    return bq_vreg_mv(vreg) == CHARGE_VOLTAGE_MV &&
           (iindpm_ma == INPUT_CURRENT_20V_MA ||
            iindpm_ma == INPUT_CURRENT_15V_MA) &&
           (pin2 & _BV(3)) != 0u && (ctrl1 & _BV(5)) != 0u &&
           (ctrl2 & (_BV(5) | _BV(4) | _BV(2) | _BV(1))) == (_BV(5) | _BV(2)) &&
           (ctrl3 & (_BV(5) | _BV(2))) == _BV(5) &&
           (timer & (_BV(5) | _BV(4))) == 0u &&
           (converter1 & _BV(5)) == 0u;
}

static void input_adc_init(void)
{
    ADMUX = _BV(REFS0) | INPUT_SENSE_ADC_CHANNEL; /* AVCC reference, ADC1. */
    ADCSRA = _BV(ADEN) | _BV(ADPS1) | _BV(ADPS0); /* 1 MHz / 8 = 125 kHz. */
    DIDR0 |= _BV(ADC1D);
}

static uint16_t input_voltage_mv(void)
{
    uint16_t sum = 0u;
    for (uint8_t i = 0u; i < 16u; ++i) {
        ADCSRA |= _BV(ADSC);
        while ((ADCSRA & _BV(ADSC)) != 0u) { }
        sum = (uint16_t)(sum + ADC);
    }
    const uint16_t adc = (uint16_t)((sum + 8u) / 16u);
    return (uint16_t)(((uint32_t)adc * INPUT_ADC_REFERENCE_MV *
        (INPUT_DIVIDER_TOP_KOHM + INPUT_DIVIDER_BOT_KOHM) +
        (1023u * INPUT_DIVIDER_BOT_KOHM / 2u)) /
        (1023u * INPUT_DIVIDER_BOT_KOHM));
}

static bool external_power_selected(void)
{
    return (PWR_SRC_INPUT & _BV(PWR_SRC_PIN)) != 0u;
}

static input_profile_t input_profile(bool pd_valid,
                                     bool external_selected, uint16_t vin_mv)
{
    input_profile_t profile = {INPUT_NONE, 0u, 0u, vin_mv};

    /* PWR_SRC_SENSE is the actual Robotont source-selection command. Do not
       charge merely because voltage is visible while the system remains on
       the battery path. Also reject external inputs below the charger limit. */
    if (!external_selected || vin_mv < DC_INPUT_MIN_MV) return profile;

    if (pd_valid && vin_mv >= USB_PD_20V_MIN_MV &&
        vin_mv <= USB_PD_20V_MAX_MV) {
        profile.source = INPUT_USB_20V;
        profile.charge_limit_ma = CHARGE_CURRENT_20V_MA;
        profile.input_limit_ma = INPUT_CURRENT_20V_MA;
        return profile;
    }
    if (pd_valid && vin_mv >= USB_PD_15V_MIN_MV &&
        vin_mv <= USB_PD_15V_MAX_MV) {
        profile.source = INPUT_USB_15V;
        profile.charge_limit_ma = CHARGE_CURRENT_15V_MA;
        profile.input_limit_ma = INPUT_CURRENT_15V_MA;
        return profile;
    }

    /* The source switch selected external power but STUSB has no matching
       attached PD contract, therefore this is the DC input. */
    profile.source = INPUT_DC;
    if (vin_mv >= DC_20V_PROFILE_MIN_MV) {
        profile.charge_limit_ma = CHARGE_CURRENT_20V_MA;
        profile.input_limit_ma = INPUT_CURRENT_20V_MA;
    } else {
        profile.charge_limit_ma = CHARGE_CURRENT_15V_MA;
        profile.input_limit_ma = INPUT_CURRENT_15V_MA;
    }
    return profile;
}

static const char *charge_state(uint8_t n)
{
    static const char s0[] PROGMEM = "off";
    static const char s1[] PROGMEM = "trickle";
    static const char s2[] PROGMEM = "precharge";
    static const char s3[] PROGMEM = "fast_cc";
    static const char s4[] PROGMEM = "taper_cv";
    static const char s5[] PROGMEM = "reserved";
    static const char s6[] PROGMEM = "topoff";
    static const char s7[] PROGMEM = "done";
    static const char *const table[] PROGMEM = {s0,s1,s2,s3,s4,s5,s6,s7};
    return (const char *)pgm_read_word(&table[n & 7u]);
}

static void log_status(bool configured, const battery_telemetry_t *battery,
                       uint16_t active_charge_current_ma,
                       input_source_t input_source, uint16_t input_mv,
                       bool external_selected)
{
    uint8_t s1, s2, fault, part, pin1, pin2;
    uint16_t ichg, iindpm, vreg;
    if (!bq_read8(REG_STATUS1, &s1) || !bq_read8(REG_STATUS2, &s2) ||
        !bq_read8(REG_FAULT, &fault) || !bq_read8(REG_PART_INFO, &part) ||
        !bq_read8(REG_PIN_STATUS1, &pin1) || !bq_read8(REG_PIN_STATUS2, &pin2) ||
        !bq_read16(REG_ICHG, &ichg) || !bq_read16(REG_IINDPM, &iindpm) ||
        !bq_read16(REG_VREG, &vreg)) {
        LOG("bq=offline charge=disabled\r\n");
        charge_disable();
        return;
    }

    LOG("bq=ok cfg="); log_u16(configured ? 1u : 0u);
    LOG(" state="); log_pgm(charge_state(s1));
    LOG(" pg="); log_u16((s1 >> 7) & 1u);
    LOG(" V_input=");
    if (input_source == INPUT_USB_20V) LOG("USB_20V");
    else if (input_source == INPUT_USB_15V) LOG("USB_15V");
    else if (input_source == INPUT_DC) LOG("DC");
    else LOG("NONE");
    LOG(" v_input_mV="); log_u16(input_mv);
    LOG(" external_selected="); log_u16(external_selected ? 1u : 0u);
    LOG(" ichg_reg_mA="); log_u16(bq_current_ma(ichg));
    LOG(" ichg_expected_mA="); log_u16(active_charge_current_ma);
    LOG(" ichg_match=");
    if (active_charge_current_ma != 0u)
        log_u16(bq_current_ma(ichg) == active_charge_current_ma ? 1u : 0u);
    else
        LOG("NA");
    LOG(" iin_reg_mA="); log_u16(bq_current_ma(iindpm));
    LOG(" vreg_reg_mV="); log_u16(bq_vreg_mv(vreg));
    LOG(" ichg_override="); log_u16((pin2 >> 3) & 1u);
    LOG(" battery_safe="); log_u16(battery->safe ? 1u : 0u);
    if (battery->valid) {
        LOG(" vbat_mV="); log_u16(battery->pack_mv);
        LOG(" cell1_mV="); log_u16(battery->cell_mv[0]);
        LOG(" cell2_mV="); log_u16(battery->cell_mv[1]);
        LOG(" cell3_mV="); log_u16(battery->cell_mv[2]);
        LOG(" cell4_mV="); log_u16(battery->cell_mv[3]);
        LOG(" cell5_mV="); log_u16(battery->cell_mv[4]);
        LOG(" cell_temp_deciC="); log_i16(battery->temp_deci_c);
    } else {
        LOG(" vbat_mV=NA cell1_mV=NA cell2_mV=NA cell3_mV=NA cell4_mV=NA cell5_mV=NA cell_temp_deciC=NA");
    }
    LOG(" iindpm="); log_u16((s1 >> 6) & 1u);
    LOG(" vindpm="); log_u16((s1 >> 5) & 1u);
    LOG(" thermal_reg="); log_u16((s1 >> 4) & 1u);
    LOG(" fault=0x"); log_hex8(fault);
    LOG(" tshut="); log_u16((fault >> 2) & 1u);
    LOG("\r\n");
}

int main(void)
{
    wdt_disable();
    charge_disable();
    LOG_PORT |= _BV(LOG_PIN);
    LOG_DDR |= _BV(LOG_PIN);

    BAT_EN_PORT |= _BV(BAT_EN_PIN);
    BAT_EN_DDR |= _BV(BAT_EN_PIN);
    ow_release();

    /* PB7 is driven by the mainboard's LM393 source-selection logic. */
    PWR_SRC_DDR &= (uint8_t)~_BV(PWR_SRC_PIN);
    PWR_SRC_PORT &= (uint8_t)~_BV(PWR_SRC_PIN);
    input_adc_init();

    twi_init();

    _delay_ms(250);
    LOG("robotont mainboard charger test fw 0.1; BQ25690 addr=0x6A; log=9600-8N1\r\n");
    bool configured = charger_configure();
    uint16_t active_charge_current_ma = 0u;
    battery_telemetry_t battery = {0};
    uint8_t battery_poll_countdown = 0u;
    uint8_t battery_absent_count = 0u;
    uint8_t protection_ready_count = 0u;
    bool protection_reset_attempted = false;
    if (!configured) charge_disable();

    for (;;) {
        /* Input-power insertion can reset the charger without resetting this
           MCU. Never trust the cached configured flag: disable CE first and
           restore the complete configuration if any static setting changed. */
        if (configured && !charger_static_configuration_valid()) {
            charge_disable();
            active_charge_current_ma = 0u;
            configured = false;
            LOG("bq configuration lost; charging disabled; reconfiguring\r\n");
        }
        /* BQ25690 can become responsive after the MCU has already booted.
           Keep charging disabled and retry the complete safe configuration
           instead of latching a transient startup failure until reset. */
        if (!configured) configured = charger_configure();
        if (battery_poll_countdown == 0u) {
            battery_read(&battery);
            battery_poll_countdown = 0u;
        } else {
            --battery_poll_countdown;
        }
        if (battery.valid) {
            battery_absent_count = 0u;
        } else if (battery_absent_count < 10u) {
            ++battery_absent_count;
            if (battery_absent_count == 10u) protection_reset_attempted = false;
        }
        if (battery_ready_for_protection_reset(&battery)) {
            if (protection_ready_count < 3u) ++protection_ready_count;
        } else {
            protection_ready_count = 0u;
        }
        if (configured && !protection_reset_attempted && protection_ready_count >= 3u) {
            charge_disable();
            active_charge_current_ma = 0u;
            protection_reset_attempted = true;
            if (makita_clear_protection_latch())
                LOG("battery protection latch reset\r\n");
            else
                LOG("battery protection latch reset failed\r\n");
            battery_read(&battery);
        }
        const bool pd_valid = usb_pd_contract();
        const bool external_selected = external_power_selected();
        const uint16_t vin_mv = input_voltage_mv();
        const input_profile_t input = input_profile(pd_valid,
                                                    external_selected, vin_mv);
        uint16_t requested_current_ma = battery.valid ?
            charge_current_for_temperature(battery.temp_deci_c) : 0u;
        if (requested_current_ma > input.charge_limit_ma)
            requested_current_ma = input.charge_limit_ma;

        if (configured && input.source != INPUT_NONE && battery.safe &&
            requested_current_ma != 0u) {
            if (!bq_iindpm_is(input.input_limit_ma) &&
                !bq_set_iindpm_ma(input.input_limit_ma)) {
                charge_disable();
                active_charge_current_ma = 0u;
                configured = false;
            }
            if (configured) {
                if (requested_current_ma != active_charge_current_ma) {
                    if (bq_set_ichg_ma(requested_current_ma))
                        active_charge_current_ma = requested_current_ma;
                    else {
                        active_charge_current_ma = 0u;
                        /* The charger can reset when input power appears after
                           the MCU has booted. A failed readback invalidates the
                           whole cached configuration so the next loop programs
                           and verifies every safety-critical register again. */
                        configured = false;
                    }
                }
                if (active_charge_current_ma != 0u) charge_enable();
                else charge_disable();
            }
        } else {
            charge_disable();
            active_charge_current_ma = 0u;
        }
        log_status(configured, &battery, active_charge_current_ma, input.source,
                   input.voltage_mv, external_selected);
        _delay_ms(1000);
    }
}
