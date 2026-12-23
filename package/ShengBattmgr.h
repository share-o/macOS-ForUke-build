/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* PMIC GLINK battery & 45W fast-charger codec for Xiaomi Pad 7 (uke / SM7675).
 * Property IDs verified against stock uke qti_battery_charger.ko.
 * Supports QC2.0 / QC3.0 / QC3+ / PD2.0 / PD3.0 / PD PPS / MI FC2.0 telemetry
 * and safe input-current / thermal-level / PD-verification control. */
#ifndef SHENG_BATTMGR_H
#define SHENG_BATTMGR_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define SHENG_BATTMGR_OWNER 32778u  /* the battery manager; 32779 is the USB-C port manager on the same channel */
#define SHENG_BATTMGR_TYPE_REQUEST 1u
#define SHENG_BATTMGR_TYPE_NOTIFY 2u
#define SHENG_BATTMGR_OP_REQUEST_NOTIFICATION 0x04u
#define SHENG_BATTMGR_OP_NOTIFICATION 0x07u
#define SHENG_BATTMGR_OP_BATTERY_GET 0x30u
#define SHENG_BATTMGR_OP_BATTERY_SET 0x31u
#define SHENG_BATTMGR_OP_USB_GET 0x32u
#define SHENG_BATTMGR_OP_USB_SET 0x33u
#define SHENG_BATTMGR_OP_BOARD_GET 0x50u
#define SHENG_BATTMGR_OP_BOARD_SET 0x51u
#define SHENG_BATTMGR_REQUEST_BYTES 24u
#define SHENG_BATTMGR_ENABLE_BYTES 28u

/* Charging protocol classification */
enum {
    BmProtoNone = 0,
    BmProtoUsbSdp = 1,
    BmProtoUsbCdp = 2,
    BmProtoUsbDcp = 3,
    BmProtoTypeC = 4,
    BmProtoQc2 = 5,
    BmProtoQc3 = 6,
    BmProtoQc3Plus = 7,
    BmProtoPd2 = 8,
    BmProtoPd3 = 9,
    BmProtoPdPps = 10,
    BmProtoMiFc2 = 11,
};

/* The fields one refresh reads, in order (valid has a bit per field, up to 64). */
enum {
    /* Core battery telemetry (OP_BATTERY_GET 0x30) */
    BmStatus, BmHealth, BmPresent, BmChargeType, BmCapacity, BmSoh, BmOcv,
    BmVoltage, BmVoltageMax, BmCurrent, BmThermalLevel, BmChargeCurrent,
    BmTemperature, BmTechnology, BmCharge, BmCycles, BmDesign, BmFull,
    BmTimeToFull, BmTimeToEmpty, BmResistance,
    /* Core USB charger telemetry (OP_USB_GET 0x32) */
    BmUsbOnline, BmUsbVoltage, BmUsbVoltageMax, BmUsbCurrent,
    BmUsbMax, BmUsbLimit, BmUsbType, BmUsbAdapter,
    /* Legacy dual-gauge slots kept for ABI/raw-stats compatibility */
    BmGauge1Remaining, BmGauge1Full, BmGauge2Remaining, BmGauge2Full,
    /* Uke Xiaomi board extension telemetry (OP_BOARD_GET 0x50, verified from qti_battery_charger.ko) */
    BmAuthentic, BmBapMatch, BmRealType, BmAdapterId, BmAdapterSvid, BmPdVerified,
    BmCpMode, BmCpBusCurrent, BmCpBusVoltage, BmInputSuspend, BmFastchgMode,
    BmSocDecimal, BmApdoMax, BmPowerMax, BmTypecMode,
    BmFg1Qmax, BmFg1Fcc, BmFg1Soh, BmFg1Cycle, BmSohNew,
    BmSlaveAuthentic,
    BmFields
};

typedef struct {
    int32_t value[BmFields];
    uint64_t valid;               /* bit per field */
    uint64_t board_unavailable;   /* isolate unsupported/timed-out board fields until reconnect */
    uint8_t cursor, in_flight, enabled, slow_due;
    uint32_t cycles_done, responses, notifications, errors, timeouts, ignored;
    uint32_t refresh_wanted;      /* a notification asked for a new cycle while one ran */
    int last_timeout;             /* the field the last timeout skipped, -1 none */
    uint8_t poisoned, notification_pending;

    /* Active 45W charger control state (OP_USB_SET / OP_BATTERY_SET / OP_BOARD_SET) */
    uint32_t sdp_limit_ua;        /* USB SDP input current limit (default 900 mA) */
    uint8_t fastchg_enabled;      /* 1: enable active fast-charge unlock (default 1) */
    int32_t limit_port;           /* last observed usb_type for retry budgeting */
    uint32_t set_opcode;          /* pending SET opcode (0 = none) */
    uint32_t set_property;        /* pending SET property */
    uint32_t set_value;           /* pending SET value */
    uint8_t set_in_flight;        /* 1 while awaiting SET response */
    uint8_t limit_tries;          /* USB ICL retries for current plug */
    uint8_t thermal_tries;        /* thermal_level=0 retries for current plug */
    uint8_t suspend_tries;        /* input_suspend=0 retries for current plug */
    uint8_t authentic_tries;      /* authentic=1 retries for ADSP fast-charge unlock */
    uint8_t bap_tries;            /* bap_match=1 retries for ADSP fast-charge unlock */
    uint8_t pd_verify_tries;      /* pd_verifed=1 retries for current plug */
    uint32_t limit_sets;          /* total successful SETs */
    int32_t limit_result;         /* last SET result code */
} ShengBattmgr;

/* What a power source shows. Temperatures are hundredths of a degree Celsius.
 * Current is converted from discharge-positive to charge-positive. */
typedef struct {
    int present, external, charging, fully_charged, critical;
    int percent;                  /* 0..100 */
    int soc_decimal;              /* 0..99, -1 unknown */
    int charge_known;             /* percent comes from a reading, not a default */
    int voltage_mv, voltage_max_mv, ocv_mv;
    int current_ma, charge_current_ma;  /* current: positive while charging */
    int temperature, temperature_valid; /* hundredths of deg C */
    int raw_mah, full_mah, design_mah, qmax_mah, cycles;
    int health;                   /* POWER_SUPPLY_HEALTH_* */
    int soh;                      /* 0..100, -1 unknown */
    int technology;               /* POWER_SUPPLY_TECHNOLOGY_* */
    int resistance_mohm;          /* -1 unknown */
    int charge_type;              /* POWER_SUPPLY_CHARGE_TYPE_* */
    int thermal_level;            /* -1 unknown */
    int authentic;                /* -1 unknown, 0/1 */
    int bap_match;                /* -1 unknown, 0/1 */
    int input_suspend;            /* -1 unknown, 0/1 */
    int time_to_empty_min, time_to_full_min;  /* -1 unknown */

    /* Adapter & 45W fast-charge protocol info */
    uint32_t adapter_family;      /* kIOPSFamilyCode value, 0 when no adapter */
    int protocol;                 /* BmProto* */
    int real_type;                /* raw XM_PROP_REAL_TYPE, -1 unknown */
    int usb_type;                 /* raw USB_TYPE, -1 unknown */
    int typec_mode;               /* raw XM_PROP_TYPEC_MODE, -1 unknown */
    int adapter_mv, adapter_max_mv, adapter_ma, adapter_max_ma, input_limit_ma;
    int cp_mv, cp_ma;             /* charge pump bus voltage/current */
    int adapter_watts;            /* advertised/negotiated watts (e.g. 45W) */
    int live_watts;               /* live input watts */
    int power_max_watts;          /* XM_PROP_POWER_MAX (W), 0 unknown */
    int apdo_max_watts;           /* XM_PROP_APDO_MAX (W), 0 unknown */
    int fastchg_mode;             /* XM_PROP_FASTCHGMODE */
    int cp_mode;                  /* XM_PROP_CP_MODE */
    int pd_verified;              /* XM_PROP_PD_VERIFED */
    uint32_t adapter_id;          /* XM_PROP_ADAPTER_ID */
    uint32_t adapter_svid;        /* XM_PROP_ADAPTER_SVID */
} ShengBatterySnapshot;

enum {BmIgnored = 0, BmAnswer = 1, BmCycleDone = 2, BmNotified = 3, BmEnabled = 4};

void sheng_battmgr_init(ShengBattmgr *b);
uint32_t sheng_battmgr_enable_request(uint8_t out[SHENG_BATTMGR_ENABLE_BYTES]);
void sheng_battmgr_refresh(ShengBattmgr *b, int slow);
uint32_t sheng_battmgr_next(ShengBattmgr *b, uint8_t out[SHENG_BATTMGR_REQUEST_BYTES]);
int sheng_battmgr_timeout(ShengBattmgr *b);
int sheng_battmgr_receive(ShengBattmgr *b, const uint8_t *data, uint32_t length);
void sheng_battmgr_snapshot(const ShengBattmgr *b, ShengBatterySnapshot *s);
const char *sheng_battmgr_protocol_name(int protocol);
const char *sheng_battmgr_health_name(int health);
const char *sheng_battmgr_charge_type_name(int charge_type);

#ifdef __cplusplus
}
#endif
#endif
