/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Minimal SM7675 ADSP SSC (SNS_CLIENT_SVC, QMI service 0x190) accelerometer client over ShengQrtr.
 * Queries the "accel" SUID when 0x190 appears on QRTR, enables a 10 Hz stream if available,
 * feeds SensorsOrient for 4-way orientation edges, and publishes diagnostics in native_ssc_text. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "QcomQrtr.h"
#include "SensorsPb.h"
#include "SensorsSsc.h"
#include "SensorsFixed.h"
#include "SensorsOrient.h"

/* [0] stage (0 init, 1 bound, 2 suid_sent, 3 suid_rx, 4 stream_sent, 5 streaming),
 * [1] suid_count, [2] sample_count, [3] orient_state (SNO_*), [4] orient_seq,
 * [5] mx (milli m/s^2), [6] my, [7] mz */
volatile int32_t native_ssc_stats[8];
char native_ssc_text[160];

enum { kSscPort = 2 };

static uint16_t gTxId = 1;
static uint32_t gRemoteNode = 0;
static uint32_t gRemotePort = 0;
static int gBound = 0;
static int gSuidSent = 0;
static int gStreamSent = 0;
static int gHasAccel = 0;
static SscSuid gAccelSuid;
static SnoState gOrient;
static uint32_t gRxCount = 0;
static uint32_t gRespOk = 0;
static uint32_t gRespErr = 0;
static uint32_t gLastErr = 0;
static uint64_t gSampleTickMs = 0;

static void appendStr(char *out, unsigned *at, unsigned cap, const char *s)
{
    while (*s && *at + 1 < cap) out[(*at)++] = *s++;
}

static void appendInt(char *out, unsigned *at, unsigned cap, int32_t v)
{
    char buf[16];
    unsigned n = 0;
    uint32_t u;
    if (v < 0) {
        if (*at + 1 < cap) out[(*at)++] = '-';
        u = (uint32_t)(-(v + 1)) + 1u;
    } else {
        u = (uint32_t)v;
    }
    do { buf[n++] = (char)('0' + (u % 10u)); u /= 10u; } while (u && n < sizeof(buf));
    while (n && *at + 1 < cap) out[(*at)++] = buf[--n];
}

static void appendHex64(char *out, unsigned *at, unsigned cap, uint64_t v)
{
    for (int shift = 60; shift >= 0 && *at + 1 < cap; shift -= 4)
        out[(*at)++] = "0123456789abcdef"[(v >> shift) & 15u];
}

static void updateText(void)
{
    unsigned at = 0;
    const unsigned cap = sizeof(native_ssc_text);
    appendStr(native_ssc_text, &at, cap, "st=");
    appendInt(native_ssc_text, &at, cap, native_ssc_stats[0]);
    appendStr(native_ssc_text, &at, cap, " rx=");
    appendInt(native_ssc_text, &at, cap, (int32_t)gRxCount);
    appendStr(native_ssc_text, &at, cap, " rsp=");
    appendInt(native_ssc_text, &at, cap, (int32_t)gRespOk);
    appendStr(native_ssc_text, &at, cap, "/");
    appendInt(native_ssc_text, &at, cap, (int32_t)gRespErr);
    if (gLastErr) {
        appendStr(native_ssc_text, &at, cap, " err=");
        appendInt(native_ssc_text, &at, cap, (int32_t)gLastErr);
    }
    appendStr(native_ssc_text, &at, cap, " suid=");
    appendInt(native_ssc_text, &at, cap, native_ssc_stats[1]);
    if (gHasAccel) {
        appendStr(native_ssc_text, &at, cap, "(");
        appendHex64(native_ssc_text, &at, cap, gAccelSuid.low);
        appendStr(native_ssc_text, &at, cap, ")");
    }
    appendStr(native_ssc_text, &at, cap, " smp=");
    appendInt(native_ssc_text, &at, cap, native_ssc_stats[2]);
    appendStr(native_ssc_text, &at, cap, " xyz=");
    appendInt(native_ssc_text, &at, cap, native_ssc_stats[5]);
    appendStr(native_ssc_text, &at, cap, ",");
    appendInt(native_ssc_text, &at, cap, native_ssc_stats[6]);
    appendStr(native_ssc_text, &at, cap, ",");
    appendInt(native_ssc_text, &at, cap, native_ssc_stats[7]);
    appendStr(native_ssc_text, &at, cap, " ori=");
    appendInt(native_ssc_text, &at, cap, native_ssc_stats[3]);
    appendStr(native_ssc_text, &at, cap, " seq=");
    appendInt(native_ssc_text, &at, cap, native_ssc_stats[4]);
    native_ssc_text[at] = 0;
}

static int sendSscReq(QcomQrtr *q, const SscSuid *suid, uint32_t msg_id,
                      const uint8_t *payload, uint32_t payload_len)
{
    uint8_t msg[384];
    uint8_t qmi[448];
    const uint32_t mlen = ssc_build_request(msg, sizeof(msg), suid, msg_id,
                                            SSC_DELIVERY_WAKEUP, payload, payload_len, -1);
    if (!mlen) return -1;
    const uint32_t qlen = ssc_build_qmi_request(qmi, sizeof(qmi), gTxId++, msg, mlen, -1);
    if (!qlen) return -1;
    return qcom_qrtr_send_data(q, kSscPort, gRemoteNode, gRemotePort, qmi, qlen);
}

static void startAccelStream(QcomQrtr *q)
{
    if (!gHasAccel || gStreamSent) return;
    uint8_t cfg[32];
    /* 10.0 Hz IEEE-754 float32 = 0x41200000 */
    const uint32_t clen = ssc_build_sensor_config(cfg, sizeof(cfg), 0x41200000u);
    if (!clen) return;
    if (sendSscReq(q, &gAccelSuid, SSC_MSG_SENSOR_CONFIG, cfg, clen) == 0) {
        gStreamSent = 1;
        native_ssc_stats[0] = 4;
        updateText();
    }
}

static void sscReceive(void *context, QcomQrtr *q, uint32_t port, uint32_t node,
                       uint32_t from_port, const uint8_t *data, uint32_t length)
{
    (void)context; (void)port; (void)node; (void)from_port;
    gRxCount++;
    SscQmi m;
    if (ssc_qmi_parse(data, length, &m) != 0) {
        updateText();
        return;
    }
    if (m.type == SSC_QMI_RESPONSE && m.message == SSC_QMI_REQ) {
        SscResponse r;
        if (ssc_qmi_response(&m, &r) == 0 && ssc_response_ok(&r)) {
            gRespOk++;
        } else {
            gRespErr++;
            gLastErr = (uint32_t)r.error;
        }
        updateText();
        return;
    }
    if (m.type == SSC_QMI_INDICATION &&
        (m.message == SSC_QMI_REPORT || m.message == SSC_QMI_JUMBO_REPORT)) {
        int has_client = 0;
        uint64_t client_id = 0;
        const uint8_t *evmsg = NULL;
        uint32_t evlen = 0;
        if (ssc_qmi_report(&m, &has_client, &client_id, &evmsg, &evlen) != 0) {
            updateText();
            return;
        }
        SscEvents evs;
        if (ssc_events_open(&evs, evmsg, evlen) != 0) {
            updateText();
            return;
        }
        SscEvent ev;
        while (ssc_events_next(&evs, &ev) == 1) {
            if (evs.has_suid && ssc_suid_equal(&evs.suid, &ssc_suid_lookup) &&
                ev.msg_id == SSC_MSG_SUID_EVENT) {
                SscSuidEvent se;
                if (ssc_parse_suid_event(ev.payload, ev.length, &se) == 0) {
                    native_ssc_stats[1] = (int32_t)se.count;
                    if (native_ssc_stats[0] < 3) native_ssc_stats[0] = 3;
                    if (se.count > 0 && strcmp(se.data_type, "accel") == 0) {
                        gAccelSuid = se.suid[0];
                        gHasAccel = 1;
                        startAccelStream(q);
                    }
                }
            } else if (gHasAccel && evs.has_suid && ssc_suid_equal(&evs.suid, &gAccelSuid) &&
                       ev.msg_id == SSC_MSG_SENSOR_EVENT) {
                SscSensorEvent se;
                if (ssc_parse_sensor_event(ev.payload, ev.length, &se) == 0 && se.count >= 3) {
                    native_ssc_stats[0] = 5;
                    native_ssc_stats[2] = native_ssc_stats[2] + 1;
                    native_ssc_stats[5] = sfx_milli(se.data[0]);
                    native_ssc_stats[6] = sfx_milli(se.data[1]);
                    native_ssc_stats[7] = sfx_milli(se.data[2]);
                    const int32_t ax = sfx_accel_ios(se.data[0]);
                    const int32_t ay = sfx_accel_ios(se.data[1]);
                    const int32_t az = sfx_accel_ios(se.data[2]);
                    /* 10 Hz stream -> ~100 ms per sample */
                    gSampleTickMs += 100u;
                    const int st = sno_update(&gOrient, ax, ay, az, gSampleTickMs);
                    if (st > 0) {
                        native_ssc_stats[3] = st;
                        native_ssc_stats[4] = native_ssc_stats[4] + 1;
                    }
                }
            }
        }
        updateText();
    }
}

void sheng_ssc_attach(QcomQrtr *q)
{
    if (!q || gBound) return;
    sno_init(&gOrient);
    if (qcom_qrtr_add_client(q, kSscPort, sscReceive, NULL) == 0) {
        gBound = 1;
        native_ssc_stats[0] = 1;
        updateText();
    }
}

void sheng_ssc_reset(void)
{
    gSuidSent = 0;
    gStreamSent = 0;
    gHasAccel = 0;
    gRemoteNode = 0;
    gRemotePort = 0;
    gSampleTickMs = 0;
    sno_init(&gOrient);
    native_ssc_stats[0] = gBound ? 1 : 0;
    updateText();
}

void sheng_ssc_poll(QcomQrtr *q)
{
    if (!q || !gBound || gSuidSent) return;
    const int idx = qcom_qrtr_find_remote(q, SSC_QMI_SERVICE);
    if (idx < 0) return;
    gRemoteNode = q->remote[idx].node;
    gRemotePort = q->remote[idx].port;
    uint8_t suid_req[64];
    const uint32_t rlen = ssc_build_suid_req(suid_req, sizeof(suid_req), "accel", 1, 1);
    if (!rlen) return;
    if (sendSscReq(q, &ssc_suid_lookup, SSC_MSG_SUID_REQ, suid_req, rlen) == 0) {
        gSuidSent = 1;
        native_ssc_stats[0] = 2;
        updateText();
    }
}
