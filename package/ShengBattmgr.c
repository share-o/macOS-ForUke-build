/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "ShengBattmgr.h"

/* Battery properties on Uke (SM7675) firmware (qti_battery_charger.ko):
 * OP_BATTERY_GET (0x30):
 *   0 status, 1 health, 2 present, 3 charge_type, 4 capacity (0.01%), 5 soh (%),
 *   6 ocv (uV), 7 voltage_now (uV), 8 voltage_max (uV), 9 current_now (uA),
 *   10 thermal_level, 11 thermal_level_max, 12 constant_charge_current (uA),
 *   13 temp (0.01 C), 14 technology, 15 charge_counter (mAh or uAh),
 *   16 cycle_count, 17 charge_full_design, 18 charge_full, 19 model (string),
 *   20 time_to_full (s), 21 time_to_empty (s), 22 resistance (uOhm).
 * OP_USB_GET (0x32):
 *   0 online, 1 voltage_now (uV), 2 voltage_max (uV), 3 current_now (uA),
 *   4 current_max (uA), 5 input_current_limit (uA), 6 usb_type, 7 adapter_type.
 * OP_BOARD_GET (0x50) / OP_BOARD_SET (0x51) verified from stock uke qti_battery_charger.ko:
 *   0x04 authentic, 0x08 real_type, 0x1d adapter_id, 0x1e adapter_svid,
 *   0x1f pd_verifed, 0x23 cp_mode, 0x26 bq2597x_bus_current, 0x29 bq2597x_bus_voltage,
 *   0x35 input_suspend, 0x36 fastchg_mode, 0x38 soc_decimal, 0x3b apdo_max,
 *   0x3c power_max, 0x81 typec_mode, 0xc2 fg1_qmax, 0xc3 fg1_rm, 0xc4 fg1_fcc,
 *   0xc5 fg1_soh, 0xfb soh_new. */
static const struct {uint8_t opcode, property, slow;} kFields[BmFields] = {
    [BmStatus]        = {SHENG_BATTMGR_OP_BATTERY_GET, 0,    0},
    [BmHealth]        = {SHENG_BATTMGR_OP_BATTERY_GET, 1,    1},
    [BmPresent]       = {SHENG_BATTMGR_OP_BATTERY_GET, 2,    0},
    [BmChargeType]    = {SHENG_BATTMGR_OP_BATTERY_GET, 3,    0},
    [BmCapacity]      = {SHENG_BATTMGR_OP_BATTERY_GET, 4,    0},
    [BmSoh]           = {SHENG_BATTMGR_OP_BATTERY_GET, 5,    1},
    [BmOcv]           = {SHENG_BATTMGR_OP_BATTERY_GET, 6,    0},
    [BmVoltage]       = {SHENG_BATTMGR_OP_BATTERY_GET, 7,    0},
    [BmVoltageMax]    = {SHENG_BATTMGR_OP_BATTERY_GET, 8,    1},
    [BmCurrent]       = {SHENG_BATTMGR_OP_BATTERY_GET, 9,    0},
    [BmThermalLevel]  = {SHENG_BATTMGR_OP_BATTERY_GET, 10,   0},
    [BmChargeCurrent] = {SHENG_BATTMGR_OP_BATTERY_GET, 12,   0},
    [BmTemperature]   = {SHENG_BATTMGR_OP_BATTERY_GET, 13,   0},
    [BmTechnology]    = {SHENG_BATTMGR_OP_BATTERY_GET, 14,   1},
    [BmCharge]        = {SHENG_BATTMGR_OP_BATTERY_GET, 15,   0},
    [BmCycles]        = {SHENG_BATTMGR_OP_BATTERY_GET, 16,   1},
    [BmDesign]        = {SHENG_BATTMGR_OP_BATTERY_GET, 17,   1},
    [BmFull]          = {SHENG_BATTMGR_OP_BATTERY_GET, 18,   1},
    [BmTimeToFull]    = {SHENG_BATTMGR_OP_BATTERY_GET, 20,   0},
    [BmTimeToEmpty]   = {SHENG_BATTMGR_OP_BATTERY_GET, 21,   0},
    [BmResistance]    = {SHENG_BATTMGR_OP_BATTERY_GET, 22,   1},

    [BmUsbOnline]     = {SHENG_BATTMGR_OP_USB_GET,     0,    0},
    [BmUsbVoltage]    = {SHENG_BATTMGR_OP_USB_GET,     1,    0},
    [BmUsbVoltageMax] = {SHENG_BATTMGR_OP_USB_GET,     2,    0},
    [BmUsbCurrent]    = {SHENG_BATTMGR_OP_USB_GET,     3,    0},
    [BmUsbMax]        = {SHENG_BATTMGR_OP_USB_GET,     4,    0},
    [BmUsbLimit]      = {SHENG_BATTMGR_OP_USB_GET,     5,    0},
    [BmUsbType]       = {SHENG_BATTMGR_OP_USB_GET,     6,    0},
    [BmUsbAdapter]    = {SHENG_BATTMGR_OP_USB_GET,     7,    0},

    /* Uke Xiaomi board extensions (isolated automatically if any times out) */
    [BmAuthentic]     = {SHENG_BATTMGR_OP_BOARD_GET,   0x04, 0},
    [BmBapMatch]      = {SHENG_BATTMGR_OP_BOARD_GET,   0x05, 0},
    [BmRealType]      = {SHENG_BATTMGR_OP_BOARD_GET,   0x08, 0},
    [BmAdapterId]     = {SHENG_BATTMGR_OP_BOARD_GET,   0x1d, 0},
    [BmAdapterSvid]   = {SHENG_BATTMGR_OP_BOARD_GET,   0x1e, 0},
    [BmPdVerified]    = {SHENG_BATTMGR_OP_BOARD_GET,   0x1f, 0},
    [BmCpMode]        = {SHENG_BATTMGR_OP_BOARD_GET,   0x23, 0},
    [BmCpBusCurrent]  = {SHENG_BATTMGR_OP_BOARD_GET,   0x26, 0},
    [BmCpBusVoltage]  = {SHENG_BATTMGR_OP_BOARD_GET,   0x29, 0},
    [BmInputSuspend]  = {SHENG_BATTMGR_OP_BOARD_GET,   0x35, 0},
    [BmFastchgMode]   = {SHENG_BATTMGR_OP_BOARD_GET,   0x36, 0},
    [BmSocDecimal]    = {SHENG_BATTMGR_OP_BOARD_GET,   0x38, 0},
    [BmApdoMax]       = {SHENG_BATTMGR_OP_BOARD_GET,   0x3b, 0},
    [BmPowerMax]      = {SHENG_BATTMGR_OP_BOARD_GET,   0x3c, 0},
    [BmTypecMode]     = {SHENG_BATTMGR_OP_BOARD_GET,   0x81, 0},
    [BmFg1Qmax]       = {SHENG_BATTMGR_OP_BOARD_GET,   0xc2, 1},
    [BmFg1Fcc]        = {SHENG_BATTMGR_OP_BOARD_GET,   0xc4, 1},
    [BmFg1Soh]        = {SHENG_BATTMGR_OP_BOARD_GET,   0xc5, 1},
    [BmFg1Cycle]      = {SHENG_BATTMGR_OP_BOARD_GET,   0xc7, 1},
    [BmSohNew]        = {SHENG_BATTMGR_OP_BOARD_GET,   0xfb, 1},
};
_Static_assert(BmFields <= 64, "battery validity bitmap");
#define NO_CYCLE 0xff

static void put32(uint8_t *p, uint32_t v) {p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);}
static uint32_t le32(const uint8_t *p) {return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;}
static void header(uint8_t *out, uint32_t opcode)
{
    put32(out, SHENG_BATTMGR_OWNER);
    put32(out + 4, SHENG_BATTMGR_TYPE_REQUEST);
    put32(out + 8, opcode);
}

/* Auto-normalize uAh vs mAh: Uke battery is ~8850 mAh (8,850,000 uAh).
 * Values > 50000 are in uAh; values <= 50000 are already in mAh. */
static int to_mah(int32_t raw)
{
    if (raw <= 0) return 0;
    return raw > 50000 ? raw / 1000 : raw;
}

void sheng_battmgr_init(ShengBattmgr *b)
{
    for (unsigned i = 0; i < sizeof *b; ++i) ((uint8_t *)b)[i] = 0;
    b->cursor = NO_CYCLE;
    b->last_timeout = -1;
    b->sdp_limit_ua = 900000u;  /* 900 mA USB3 SDP default */
    b->fastchg_enabled = 1;
    b->limit_port = -1;
}

uint32_t sheng_battmgr_enable_request(uint8_t out[SHENG_BATTMGR_ENABLE_BYTES])
{
    header(out, SHENG_BATTMGR_OP_REQUEST_NOTIFICATION);
    put32(out + 4, SHENG_BATTMGR_TYPE_NOTIFY);
    put32(out + 12, 0);    /* battery 0 */
    put32(out + 16, 0);    /* power state */
    put32(out + 20, 1);    /* low capacity notification threshold, percent */
    put32(out + 24, 100);  /* high */
    return SHENG_BATTMGR_ENABLE_BYTES;
}

static void skip_to_wanted(ShengBattmgr *b)
{
    while (b->cursor < BmFields) {
        const uint64_t bit = UINT64_C(1) << b->cursor;
        if (kFields[b->cursor].opcode &&
            (!kFields[b->cursor].slow || b->slow_due) &&
            !(b->board_unavailable & bit))
            break;
        b->cursor++;
    }
}

static void advance(ShengBattmgr *b)
{
    b->in_flight = 0;
    b->cursor++;
    skip_to_wanted(b);
}

void sheng_battmgr_refresh(ShengBattmgr *b, int slow)
{
    if (b->poisoned) return;
    if (b->cursor != NO_CYCLE) {
        const uint32_t wanted = 1 + (slow != 0);
        if (wanted > b->refresh_wanted) b->refresh_wanted = wanted;
        return;
    }
    b->slow_due = slow || !(b->valid & (UINT64_C(1) << BmFull));
    for (unsigned i = 0; i < BmFields; ++i)
        if (!kFields[i].slow || b->slow_due) b->valid &= ~(UINT64_C(1) << i);
    b->cursor = 0;
    b->in_flight = 0;
    skip_to_wanted(b);
}

/* Decide whether any safe active charger control SET is needed after a refresh cycle:
 * 1) Unsuspend input if plugged in and suspended;
 * 2) Clear thermal throttling (thermal_level=0) when battery temp < 40 C;
 * 3) Set USB input current limit (SDP=900mA, CDP=1500mA, fast chargers up to port max);
 * 4) Unlock MI FC2.0 PD verification (pd_verifed=1) for Xiaomi SVID (0x2717) / PPS adapters. */
static void check_charger_control(ShengBattmgr *b)
{
#define HAS(f) ((b->valid >> (f)) & 1u)
#define V(f) (b->value[(f)])
    const int online = HAS(BmUsbOnline) && V(BmUsbOnline) != 0;
    const int port = online && HAS(BmUsbType) ? V(BmUsbType) : -1;
    if (!online) {
        b->limit_port = -1;
        b->limit_tries = b->thermal_tries = b->suspend_tries = b->pd_verify_tries = 0;
        b->authentic_tries = b->bap_tries = 0;
        return;
    }
    if (port != b->limit_port) {
        b->limit_port = port;
        b->limit_tries = 0;
        b->pd_verify_tries = 0;
        b->authentic_tries = 0;
        b->bap_tries = 0;
    }
    if (!b->fastchg_enabled || b->set_opcode) return;

    /* 0. Re-assert Xiaomi stock battery authentication & BAP match (ADSP resets authentic=0 after init/plug) */
    if (HAS(BmAuthentic) && V(BmAuthentic) == 0 && b->authentic_tries < 5) {
        b->set_opcode = SHENG_BATTMGR_OP_BOARD_SET;
        b->set_property = 0x04u; /* XM_PROP_AUTHENTIC */
        b->set_value = 1u;
        b->authentic_tries++;
        return;
    }
    if (HAS(BmBapMatch) && V(BmBapMatch) == 0 && b->bap_tries < 3) {
        b->set_opcode = SHENG_BATTMGR_OP_BOARD_SET;
        b->set_property = 0x05u; /* XM_PROP_BAP_MATCH */
        b->set_value = 1u;
        b->bap_tries++;
        return;
    }

    /* 1. Clear accidental input_suspend when external power is connected */
    if (HAS(BmInputSuspend) && V(BmInputSuspend) != 0 && b->suspend_tries < 2) {
        b->set_opcode = SHENG_BATTMGR_OP_BOARD_SET;
        b->set_property = 0x35u;
        b->set_value = 0u;
        b->suspend_tries++;
        return;
    }

    /* 2. Clear thermal throttling level when battery temperature is safe (< 40.00 C) */
    const int temp_safe = !HAS(BmTemperature) || (V(BmTemperature) >= 0 && V(BmTemperature) < 4000);
    if (HAS(BmThermalLevel) && V(BmThermalLevel) > 0 && temp_safe && b->thermal_tries < 3) {
        b->set_opcode = SHENG_BATTMGR_OP_BATTERY_SET;
        b->set_property = 10u; /* BATT_THERMAL_LEVEL */
        b->set_value = 0u;
        b->thermal_tries++;
        return;
    }

    /* 3. Input current limit: NEVER lower below current firmware limit.
     * For SDP (< 900 mA @ 5V) raise to sdp_limit_ua; for fast chargers / PD / QC
     * raise up to reported usb_max (capped at 5 A). */
    if (b->limit_tries < 3) {
        const int vmax_mv = HAS(BmUsbVoltageMax) ? V(BmUsbVoltageMax) / 1000 : 5000;
        const int cur_lim = HAS(BmUsbLimit) ? V(BmUsbLimit) : 0;
        uint32_t want = 0;
        if (HAS(BmUsbMax) && V(BmUsbMax) >= 1500000) {
            want = (uint32_t)V(BmUsbMax);
            if (want > 5000000u) want = 5000000u;
        } else if (vmax_mv <= 5500 && port == 1) {
            want = b->sdp_limit_ua;
        }
        if (want && (int32_t)want > cur_lim + 100000) {
            b->set_opcode = SHENG_BATTMGR_OP_USB_SET;
            b->set_property = 5u; /* USB_INPUT_CURR_LIMIT */
            b->set_value = want;
            b->limit_tries++;
            return;
        }
    }

    /* 4. MI FC2.0 PD verification is now driven cryptographically by ShengChargeAuth.c
     * (UCSI DR_Swap to host role -> SVID 0x2717 -> UVDM HMAC-SHA256 -> XM_PROP_PD_VERIFED). */
#undef HAS
#undef V
}

uint32_t sheng_battmgr_next(ShengBattmgr *b, uint8_t out[SHENG_BATTMGR_REQUEST_BYTES])
{
    if (b->poisoned || b->in_flight || b->set_in_flight || b->notification_pending) return 0;
    if (b->set_opcode) {
        header(out, b->set_opcode);
        put32(out + 12, 0);
        put32(out + 16, b->set_property);
        put32(out + 20, b->set_value);
        b->set_in_flight = 1;
        return SHENG_BATTMGR_REQUEST_BYTES;
    }
    if (b->cursor == NO_CYCLE && b->refresh_wanted) {
        const int slow = b->refresh_wanted == 2;
        b->refresh_wanted = 0;
        sheng_battmgr_refresh(b, slow);
    }
    if (b->cursor == NO_CYCLE || b->cursor >= BmFields) return 0;
    header(out, kFields[b->cursor].opcode);
    put32(out + 12, 0);
    put32(out + 16, kFields[b->cursor].property);
    put32(out + 20, 0);
    b->in_flight = 1;
    return SHENG_BATTMGR_REQUEST_BYTES;
}

static int finish(ShengBattmgr *b)
{
    if (b->cursor == NO_CYCLE || b->cursor < BmFields) return 0;
    b->cursor = NO_CYCLE;
    b->cycles_done++;
    check_charger_control(b);
    return 1;
}

int sheng_battmgr_timeout(ShengBattmgr *b)
{
    if (b->poisoned || (!b->in_flight && !b->set_in_flight && !b->notification_pending)) return BmIgnored;
    b->timeouts++;
    if (b->notification_pending) {
        b->last_timeout = -2;
        b->notification_pending = 0;
        return BmAnswer;
    }
    if (b->set_in_flight) {
        b->last_timeout = -3;
        b->set_in_flight = 0;
        b->set_opcode = 0;
        b->limit_result = -60;
        return BmAnswer;
    }
    b->last_timeout = b->cursor;
    const uint64_t bit = UINT64_C(1) << b->cursor;
    b->valid &= ~bit;
    /* Isolate optional board-extension or secondary fields that time out */
    if (kFields[b->cursor].opcode == SHENG_BATTMGR_OP_BOARD_GET ||
        b->cursor == BmResistance || b->cursor == BmOcv || b->cursor == BmSoh)
        b->board_unavailable |= bit;
    advance(b);
    return finish(b) ? BmCycleDone : BmAnswer;
}

int sheng_battmgr_receive(ShengBattmgr *b, const uint8_t *data, uint32_t length)
{
    if (b->poisoned || !data || length < 12 || le32(data) != SHENG_BATTMGR_OWNER) {b->ignored++; return BmIgnored;}
    const uint32_t type = le32(data + 4), opcode = le32(data + 8);
    if (opcode == SHENG_BATTMGR_OP_NOTIFICATION && type == SHENG_BATTMGR_TYPE_NOTIFY && length == 16) {
        b->notifications++;
        sheng_battmgr_refresh(b, 0);
        return BmNotified;
    }
    if (opcode == SHENG_BATTMGR_OP_REQUEST_NOTIFICATION && b->notification_pending &&
        (type == SHENG_BATTMGR_TYPE_NOTIFY || type == SHENG_BATTMGR_TYPE_REQUEST) && length <= 152) {
        b->notification_pending = 0;
        b->enabled = 1;
        return BmEnabled;
    }
    /* Ignore unsolicited Xiaomi 0x50 push events when we are not expecting one */
    if (type != SHENG_BATTMGR_TYPE_REQUEST) {b->ignored++; return BmIgnored;}
    if (b->set_in_flight && opcode == b->set_opcode && length >= 16) {
        b->limit_result = length >= 24 ? (int32_t)le32(data + 20) : (int32_t)le32(data + 12);
        if (!b->limit_result) b->limit_sets++;
        b->set_in_flight = 0;
        b->set_opcode = 0;
        b->responses++;
        sheng_battmgr_refresh(b, 0);
        return BmAnswer;
    }
    if (b->cursor == NO_CYCLE || b->cursor >= BmFields || !b->in_flight || length != 24) {b->ignored++; return BmIgnored;}
    const uint32_t property = le32(data + 12), value = le32(data + 16), result = le32(data + 20);
    if (opcode != kFields[b->cursor].opcode || property != kFields[b->cursor].property) {b->ignored++; return BmIgnored;}
    b->responses++;
    const int signed_field = b->cursor == BmCurrent || b->cursor == BmTemperature ||
        b->cursor == BmUsbCurrent || b->cursor == BmTimeToEmpty || b->cursor == BmTimeToFull ||
        b->cursor == BmCpBusCurrent || b->cursor == BmAdapterId;
    const int bad_value = (!signed_field && value > 0x7fffffffu) ||
        (b->cursor == BmCapacity && value > 10000) ||
        (b->cursor == BmPresent && value > 1) ||
        (b->cursor == BmStatus && value > 4) ||
        (b->cursor == BmSoh && value > 100) ||
        (b->cursor == BmFg1Soh && value > 100) ||
        (b->cursor == BmSohNew && value > 100) ||
        (b->cursor == BmTemperature && ((int32_t)value < -4000 || (int32_t)value > 9000)) ||
        (b->cursor == BmCurrent && value == 0x80000000u);
    if (result || bad_value) {
        b->errors++;
        b->valid &= ~(UINT64_C(1) << b->cursor);
    } else {
        b->value[b->cursor] = (int32_t)value;
        b->valid |= UINT64_C(1) << b->cursor;
    }
    advance(b);
    return finish(b) ? BmCycleDone : BmAnswer;
}

/* Classify active charging protocol across QC2.0 / QC3.0 / QC3+ / PD2.0 / PD3.0 / PPS / MI FC2.0.
 * QTI POWER_SUPPLY_TYPE_* values in qti_battery_charger.ko:
 *   USB=4, USB_DCP=5, USB_CDP=6, USB_ACA=7, USB_TYPE_C=8, USB_PD=9, USB_PD_DRP=10,
 *   USB_HVDCP=12, USB_HVDCP_3=13, USB_HVDCP_3P5=14, USB_FLOAT=15, USB_HVDCP_3_CLASSB=16.
 * Standard POWER_SUPPLY_USB_TYPE_* (BmUsbType):
 *   SDP=1, DCP=2, CDP=3, ACA=4, C=5, PD=6, PD_DRP=7, PD_PPS=8. */
static int classify_protocol(int usb_type, int real_type, int pd_verified, int fastchg_mode,
                             int power_max, int apdo_max, uint32_t svid,
                             int adapter_mv, int adapter_max_mv)
{
    if (pd_verified && (usb_type == 8 || real_type == 9 || real_type == 10 || apdo_max >= 27 || svid == 0x2717u))
        return BmProtoMiFc2;
    if (fastchg_mode && (svid == 0x2717u || power_max >= 33))
        return BmProtoMiFc2;
    if (usb_type == 8 || apdo_max > 0)
        return BmProtoPdPps;
    if (real_type == 14) return BmProtoQc3Plus;
    if (real_type == 13 || real_type == 16) return BmProtoQc3;
    if (real_type == 12) return BmProtoQc2;
    if (usb_type == 6 || usb_type == 7 || real_type == 9 || real_type == 10 ||
        adapter_max_mv >= 8500 || adapter_mv >= 7500)
        return (power_max >= 27 || adapter_max_mv >= 9000) ? BmProtoPd3 : BmProtoPd2;
    if (usb_type == 5 || real_type == 8) return BmProtoTypeC;
    if (usb_type == 2 || real_type == 5) return BmProtoUsbDcp;
    if (usb_type == 3 || real_type == 6) return BmProtoUsbCdp;
    if (usb_type == 1 || real_type == 4) return BmProtoUsbSdp;
    return BmProtoUsbDcp;
}

/* Map protocol to Apple kIOPSFamilyCode (0xe0004000 + n):
 * host=0, DCP=4, CDP=5, unknown=7, Type-C=9, PD=10 */
static uint32_t family_for_protocol(int proto, int usb_type)
{
    switch (proto) {
    case BmProtoMiFc2:
    case BmProtoPdPps:
    case BmProtoPd3:
    case BmProtoPd2:
        return 0xe000400au; /* kIOPSPDFamilyCode */
    case BmProtoTypeC:
        return 0xe0004009u; /* kIOPSTypeCFamilyCode */
    case BmProtoQc3Plus:
    case BmProtoQc3:
    case BmProtoQc2:
    case BmProtoUsbDcp:
        return 0xe0004004u; /* kIOPSDCPFamilyCode */
    case BmProtoUsbCdp:
        return 0xe0004005u; /* kIOPSCDPFamilyCode */
    case BmProtoUsbSdp:
        return 0xe0004000u; /* kIOPSUSBHostFamilyCode */
    default:
        return usb_type == 6 || usb_type == 7 || usb_type == 8 ? 0xe000400au : 0xe0004007u;
    }
}

const char *sheng_battmgr_protocol_name(int protocol)
{
    switch (protocol) {
    case BmProtoMiFc2:   return "MI FC2.0";
    case BmProtoPdPps:   return "USB PD 3.0 PPS";
    case BmProtoPd3:     return "USB PD 3.0";
    case BmProtoPd2:     return "USB PD 2.0";
    case BmProtoQc3Plus: return "QC3+";
    case BmProtoQc3:     return "QC3.0";
    case BmProtoQc2:     return "QC2.0";
    case BmProtoTypeC:   return "USB Type-C";
    case BmProtoUsbDcp:  return "USB DCP";
    case BmProtoUsbCdp:  return "USB CDP";
    case BmProtoUsbSdp:  return "USB SDP";
    default:             return "USB";
    }
}

const char *sheng_battmgr_health_name(int health)
{
    switch (health) {
    case 1: return "Good";
    case 2: return "Overheat";
    case 3: return "Dead";
    case 4: return "Over voltage";
    case 5: return "Failure";
    case 6: return "Cold";
    case 7: return "Watchdog timer expire";
    case 8: return "Safety timer expire";
    default: return "Good";
    }
}

const char *sheng_battmgr_charge_type_name(int charge_type)
{
    switch (charge_type) {
    case 1: return "None";
    case 2: return "Trickle";
    case 3: return "Fast";
    case 4: return "Standard";
    case 5: return "Adaptive";
    case 6: return "Custom";
    default: return "Unknown";
    }
}

void sheng_battmgr_snapshot(const ShengBattmgr *b, ShengBatterySnapshot *s)
{
#define HAS(f) ((b->valid >> (f)) & 1u)
#define V(f) (b->value[(f)])
    for (unsigned i = 0; i < sizeof *s; ++i) ((uint8_t *)s)[i] = 0;

    const int status = HAS(BmStatus) ? V(BmStatus) : 0;  /* 1 charging, 2 discharging, 3 not charging, 4 full */
    s->present = HAS(BmPresent) ? V(BmPresent) != 0 : HAS(BmCapacity);
    s->external = HAS(BmUsbOnline) && V(BmUsbOnline) != 0;

    int percent = HAS(BmCapacity) ? (V(BmCapacity) + 50) / 100 : 0;
    s->percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    s->soc_decimal = HAS(BmSocDecimal) && V(BmSocDecimal) >= 0 && V(BmSocDecimal) <= 99 ? V(BmSocDecimal) : -1;
    s->charge_known = HAS(BmCapacity);
    s->charging = s->external && status == 1;
    s->fully_charged = s->external && status == 4;
    s->critical = s->present && !s->external && s->percent <= 2;

    s->voltage_mv = HAS(BmVoltage) ? V(BmVoltage) / 1000 : 0;
    s->voltage_max_mv = HAS(BmVoltageMax) ? V(BmVoltageMax) / 1000 : 0;
    s->ocv_mv = HAS(BmOcv) ? V(BmOcv) / 1000 : 0;
    s->current_ma = HAS(BmCurrent) ? (int)(-(int64_t)V(BmCurrent) / 1000) : 0;
    s->charge_current_ma = HAS(BmChargeCurrent) ? V(BmChargeCurrent) / 1000 : 0;

    s->temperature_valid = HAS(BmTemperature) && V(BmTemperature) >= -4000 && V(BmTemperature) <= 9000;
    s->temperature = s->temperature_valid ? V(BmTemperature) : 0;

    s->raw_mah = HAS(BmCharge) && V(BmCharge) > 0 ? to_mah(V(BmCharge)) : 0;
    s->full_mah = HAS(BmFull) && V(BmFull) > 0 ? to_mah(V(BmFull))
                : (HAS(BmFg1Fcc) ? to_mah(V(BmFg1Fcc)) : 0);
    s->design_mah = HAS(BmDesign) ? to_mah(V(BmDesign)) : 0;
    s->qmax_mah = s->full_mah > 0 ? s->full_mah : (HAS(BmFg1Qmax) ? to_mah(V(BmFg1Qmax)) : 0);
    s->cycles = (HAS(BmFg1Cycle) && V(BmFg1Cycle) > 0) ? V(BmFg1Cycle) : (HAS(BmCycles) ? V(BmCycles) : 0);

    s->health = HAS(BmHealth) ? V(BmHealth) : 1;
    if (HAS(BmSohNew) && V(BmSohNew) > 0 && V(BmSohNew) <= 100) s->soh = V(BmSohNew);
    else if (HAS(BmFg1Soh) && V(BmFg1Soh) > 0 && V(BmFg1Soh) <= 100) s->soh = V(BmFg1Soh);
    else if (HAS(BmSoh) && V(BmSoh) > 0 && V(BmSoh) <= 100) s->soh = V(BmSoh);
    else if (s->full_mah > 0 && s->design_mah > 0) {
        int calc = (s->full_mah * 100 + s->design_mah / 2) / s->design_mah;
        s->soh = calc > 100 ? 100 : calc;
    } else s->soh = -1;

    s->technology = HAS(BmTechnology) ? V(BmTechnology) : 2; /* Li-ion */
    s->resistance_mohm = HAS(BmResistance) && V(BmResistance) > 0 ? V(BmResistance) / 1000 : -1;
    s->charge_type = HAS(BmChargeType) ? V(BmChargeType) : 0;
    s->thermal_level = HAS(BmThermalLevel) ? V(BmThermalLevel) : -1;
    s->authentic = HAS(BmAuthentic) ? (V(BmAuthentic) != 0) : -1;
    s->bap_match = HAS(BmBapMatch) ? (V(BmBapMatch) != 0) : -1;
    s->input_suspend = HAS(BmInputSuspend) ? (V(BmInputSuspend) != 0) : -1;

    s->time_to_empty_min = HAS(BmTimeToEmpty) && V(BmTimeToEmpty) > 0 && V(BmTimeToEmpty) < 100 * 3600 ? V(BmTimeToEmpty) / 60 : -1;
    s->time_to_full_min = HAS(BmTimeToFull) && V(BmTimeToFull) > 0 && V(BmTimeToFull) < 100 * 3600 ? V(BmTimeToFull) / 60 : -1;
    /* Fallback time estimates when gauge returns -1 */
    if (s->time_to_empty_min < 0 && !s->external && s->raw_mah > 0 && s->current_ma < -50) {
        int est = (int)(((int64_t)s->raw_mah * 60) / (-s->current_ma));
        if (est > 0 && est < 6000) s->time_to_empty_min = est;
    }
    if (s->time_to_full_min < 0 && s->charging && s->full_mah > s->raw_mah && s->current_ma > 50) {
        int est = (int)(((int64_t)(s->full_mah - s->raw_mah) * 60) / s->current_ma);
        if (est > 0 && est < 6000) s->time_to_full_min = est;
    }

    s->usb_type = HAS(BmUsbType) ? V(BmUsbType) : -1;
    s->real_type = HAS(BmRealType) ? V(BmRealType) : -1;
    s->typec_mode = HAS(BmTypecMode) ? V(BmTypecMode) : -1;

    if (s->external) {
        s->adapter_mv = HAS(BmUsbVoltage) ? V(BmUsbVoltage) / 1000 : 0;
        s->adapter_max_mv = HAS(BmUsbVoltageMax) ? V(BmUsbVoltageMax) / 1000 : 0;
        s->adapter_ma = HAS(BmUsbCurrent) ? V(BmUsbCurrent) / 1000 : 0;
        s->adapter_max_ma = HAS(BmUsbMax) ? V(BmUsbMax) / 1000 : 0;
        s->input_limit_ma = HAS(BmUsbLimit) ? V(BmUsbLimit) / 1000 : 0;
        if (s->adapter_mv < 0) s->adapter_mv = 0;
        if (s->adapter_ma < 0) s->adapter_ma = -s->adapter_ma;

        s->cp_mv = HAS(BmCpBusVoltage) && V(BmCpBusVoltage) > 0 ? V(BmCpBusVoltage) : 0;
        if (s->cp_mv > 50000) s->cp_mv /= 1000;
        s->cp_ma = HAS(BmCpBusCurrent) ? V(BmCpBusCurrent) : 0;
        if (s->cp_ma < 0) s->cp_ma = -s->cp_ma;
        if (s->cp_ma > 50000) s->cp_ma /= 1000;

        s->power_max_watts = HAS(BmPowerMax) && V(BmPowerMax) > 0 && V(BmPowerMax) <= 240 ? V(BmPowerMax) : 0;
        s->apdo_max_watts = HAS(BmApdoMax) && V(BmApdoMax) > 0 && V(BmApdoMax) <= 240 ? V(BmApdoMax) : 0;
        s->fastchg_mode = HAS(BmFastchgMode) ? (V(BmFastchgMode) != 0) : 0;
        s->cp_mode = HAS(BmCpMode) ? V(BmCpMode) : 0;
        s->pd_verified = HAS(BmPdVerified) ? (V(BmPdVerified) != 0) : 0;
        s->adapter_id = HAS(BmAdapterId) ? (uint32_t)V(BmAdapterId) : 0u;
        s->adapter_svid = HAS(BmAdapterSvid) ? (uint32_t)V(BmAdapterSvid) : 0u;

        s->protocol = classify_protocol(s->usb_type, s->real_type, s->pd_verified, s->fastchg_mode,
                                        s->power_max_watts, s->apdo_max_watts, s->adapter_svid,
                                        s->adapter_mv, s->adapter_max_mv);
        s->adapter_family = family_for_protocol(s->protocol, s->usb_type);

        const int usb_live_w = (int)(((int64_t)s->adapter_mv * s->adapter_ma + 500000) / 1000000);
        const int cp_live_w = (int)(((int64_t)s->cp_mv * s->cp_ma + 500000) / 1000000);
        s->live_watts = cp_live_w > usb_live_w ? cp_live_w : usb_live_w;

        int max_w = s->power_max_watts;
        if (s->apdo_max_watts > max_w) max_w = s->apdo_max_watts;
        if (!max_w && s->adapter_max_mv > 0 && s->adapter_max_ma > 0)
            max_w = (int)(((int64_t)s->adapter_max_mv * s->adapter_max_ma + 500000) / 1000000);
        s->adapter_watts = max_w > s->live_watts ? max_w : s->live_watts;
        if (s->adapter_watts > 45 && s->power_max_watts == 0 && s->apdo_max_watts == 0)
            s->adapter_watts = 45; /* Uke hardware wired charging ceiling is 45W */
    }
#undef HAS
#undef V
}
