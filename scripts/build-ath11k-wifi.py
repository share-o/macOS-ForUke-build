#!/usr/bin/env python3
"""Compile the ported ath11k AHB stack with the device toolchain.
Compiles the shared Linux shim/mac80211/cfg80211 objects, the ath11k
core/AHB objects and src/nw_ahb.c; reports a link audit. The full link into
the kernel is done by the board build script."""
import argparse, hashlib, json, re, subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

def stage_rx_alignment(source: Path, out: Path) -> Path:
    # Backport Mark Ruvald Pedersen's ath11k RFC PATCH 1/3, July 19, 2026:
    # https://lore.kernel.org/ath11k/20260719215817.2468580-2-wabsie@gmail.com/
    # The refill and monitor-status skbs are empty. Reserve moves both data
    # and tail; pull cannot consume a positive length from an empty skb.
    aligned, count = re.subn(
        r"skb_pull(?=\(skb,\s+PTR_ALIGN\(skb->data, DP_RX_BUFFER_ALIGN_SIZE\))",
        "skb_reserve", source.read_text(),
    )
    if count != 2:
        raise SystemExit(f"expected two ath11k RX alignment sites, found {count}")
    # WCN6750 AWDL data RX hook in ath11k_dp_rx_deliver_msdu
    rx_target = "\tieee80211_rx_napi(ar->hw, pubsta, msdu, napi);"
    rx_repl = (
        "\t{\n"
        "\t\textern int nw_awdl_bridge_is_active(void);\n"
        "\t\textern int nw_awdl_is_data_frame(const u8 *frame, size_t len);\n"
        "\t\textern int nw_awdl_data_rx_hook(const u8 *frame, size_t len, u32 freq_mhz, s8 rssi);\n"
        "\t\tif (nw_awdl_bridge_is_active() && !(rx_status->flag & RX_FLAG_8023) &&\n"
        "\t\t    nw_awdl_is_data_frame(msdu->data, msdu->len)) {\n"
        "\t\t\tnw_awdl_data_rx_hook(msdu->data, msdu->len, status->freq, status->signal);\n"
        "\t\t}\n"
        "\t}\n"
        "\tieee80211_rx_napi(ar->hw, pubsta, msdu, napi);"
    )
    if rx_target not in aligned:
        raise SystemExit("expected ieee80211_rx_napi site in ath11k dp_rx.c")
    aligned = aligned.replace(rx_target, rx_repl, 1)
    staged = out / "ath11k-src" / source.name
    staged.parent.mkdir(exist_ok=True)
    staged.write_text(aligned)
    return staged


def stage_ath11k_awdl(ath_src: Path, out: Path) -> dict[str, Path]:
    """Stage WCN6750 ath11k AWDL hooks (P2P_DEVICE vdev, non-blocking ROC,
    off-channel data TX, WMI scan/mgmt RX/TX completion callbacks)."""
    staged_dir = out / "ath11k-src"
    staged_dir.mkdir(exist_ok=True)
    overrides: dict[str, Path] = {}

    # 1. core.c: advertise P2P_DEVICE on WCN6750 (num_vdevs=3, support_off_channel_tx=true)
    core_txt = (ath_src / "core.c").read_text()
    wcn_idx = core_txt.find('.name = "wcn6750 hw1.0"')
    if wcn_idx < 0:
        raise SystemExit("wcn6750 hw1.0 entry not found in ath11k core.c")
    old_modes = ".interface_modes = BIT(NL80211_IFTYPE_STATION) |\n\t\t\t\t\tBIT(NL80211_IFTYPE_AP),"
    new_modes = (
        ".interface_modes = BIT(NL80211_IFTYPE_STATION) |\n"
        "\t\t\t\t\tBIT(NL80211_IFTYPE_AP) |\n"
        "\t\t\t\t\tBIT(NL80211_IFTYPE_P2P_DEVICE) |\n"
        "\t\t\t\t\tBIT(NL80211_IFTYPE_P2P_CLIENT) |\n"
        "\t\t\t\t\tBIT(NL80211_IFTYPE_P2P_GO),"
    )
    pos = core_txt.find(old_modes, wcn_idx)
    if pos < 0:
        raise SystemExit("wcn6750 interface_modes not found in ath11k core.c")
    core_txt = core_txt[:pos] + new_modes + core_txt[pos + len(old_modes):]
    p_core = staged_dir / "core.c"
    p_core.write_text(core_txt)
    overrides["core.c"] = p_core

    # 2. mac.c: route P2P_DEVICE data frames via WMI mgmt/offchan TX + non-blocking AWDL ROC
    mac_txt = (ath_src / "mac.c").read_text()
    tx_old = "\t} else if (ieee80211_is_mgmt(hdr->frame_control)) {"
    tx_new = (
        "\t} else if (ieee80211_is_mgmt(hdr->frame_control) ||\n"
        "\t\t   (vif->type == NL80211_IFTYPE_P2P_DEVICE &&\n"
        "\t\t    ieee80211_is_data(hdr->frame_control))) {"
    )
    if tx_old not in mac_txt:
        raise SystemExit("ath11k_mac_op_tx mgmt branch not found in mac.c")
    mac_txt = mac_txt.replace(tx_old, tx_new, 1)

    roc_old = "\targ->scan_f_passive = 1;\n\targ->burst_duration = duration;"
    roc_new = (
        "\targ->scan_f_passive = 1;\n"
        "\tbool awdl_roc = false;\n"
        "\tu32 fw_dwell = duration < 16 ? 16u : ((u32)duration > scan_time_msec ? scan_time_msec : (u32)duration);\n"
        "\tif (vif->type == NL80211_IFTYPE_P2P_DEVICE) {\n"
        "\t\textern int nw_awdl_bridge_is_active(void);\n"
        "\t\tif (nw_awdl_bridge_is_active()) {\n"
        "\t\t\targ->scan_f_offchan_mgmt_tx = 1;\n"
        "\t\t\targ->scan_f_offchan_data_tx = 1;\n"
        "\t\t\targ->dwell_time_active = fw_dwell;\n"
        "\t\t\targ->dwell_time_active_2g = fw_dwell;\n"
        "\t\t\targ->dwell_time_passive = fw_dwell;\n"
        "\t\t\targ->max_scan_time = fw_dwell + 16u < scan_time_msec ? fw_dwell + 16u : scan_time_msec;\n"
        "\t\t\tawdl_roc = true;\n"
        "\t\t}\n"
        "\t}\n"
        "\targ->burst_duration = duration;"
    )
    if roc_old not in mac_txt:
        raise SystemExit("ath11k_mac_op_remain_on_channel dwell anchor not found in mac.c")
    mac_txt = mac_txt.replace(roc_old, roc_new, 1)

    roc_wait_old = "\tret = wait_for_completion_timeout(&ar->scan.on_channel, 3 * HZ);"
    roc_wait_new = (
        "\tif (awdl_roc) {\n"
        "\t\tieee80211_queue_delayed_work(ar->hw, &ar->scan.timeout,\n"
        "\t\t\t\t\t     msecs_to_jiffies(fw_dwell + 40u));\n"
        "\t\tret = 0;\n"
        "\t\tgoto free_chan_list;\n"
        "\t}\n"
        "\tret = wait_for_completion_timeout(&ar->scan.on_channel, 3 * HZ);"
    )
    if roc_wait_old not in mac_txt:
        raise SystemExit("ath11k_mac_op_remain_on_channel wait anchor not found in mac.c")
    mac_txt = mac_txt.replace(roc_wait_old, roc_wait_new, 1)

    p_mac = staged_dir / "mac.c"
    p_mac.write_text(mac_txt)
    overrides["mac.c"] = p_mac

    # 3. wmi.c: offchan data TX command + compl event + scan_event hook + mgmt_rx hook
    wmi_txt = (ath_src / "wmi.c").read_text()
    send_old = (
        "\tcmd = (struct wmi_mgmt_send_cmd *)skb->data;\n"
        "\tcmd->tlv_header = FIELD_PREP(WMI_TLV_TAG, WMI_TAG_MGMT_TX_SEND_CMD) |\n"
        "\t\t\t  FIELD_PREP(WMI_TLV_LEN, sizeof(*cmd) - TLV_HDR_SIZE);"
    )
    send_new = (
        "\tbool offchan_data = false;\n"
        "\t{\n"
        "\t\tconst struct ieee80211_hdr *fhdr = (const struct ieee80211_hdr *)frame->data;\n"
        "\t\tif (frame->len >= 24 && ieee80211_is_data(fhdr->frame_control) &&\n"
        "\t\t    !is_multicast_ether_addr(fhdr->addr1) &&\n"
        "\t\t    test_bit(WMI_TLV_SERVICE_OFFCHAN_TX_WMI, ar->ab->wmi_ab.svc_map))\n"
        "\t\t\toffchan_data = true;\n"
        "\t}\n"
        "\tcmd = (struct wmi_mgmt_send_cmd *)skb->data;\n"
        "\tcmd->tlv_header = FIELD_PREP(WMI_TLV_TAG, offchan_data ? WMI_TAG_OFFCHAN_DATA_TX_SEND_CMD : WMI_TAG_MGMT_TX_SEND_CMD) |\n"
        "\t\t\t  FIELD_PREP(WMI_TLV_LEN, sizeof(*cmd) - TLV_HDR_SIZE);"
    )
    if send_old not in wmi_txt:
        raise SystemExit("ath11k_wmi_mgmt_send cmd anchor not found in wmi.c")
    wmi_txt = wmi_txt.replace(send_old, send_new, 1)

    send_cmd_old = "\tret = ath11k_wmi_cmd_send(wmi, skb, WMI_MGMT_TX_SEND_CMDID);"
    send_cmd_new = "\tret = ath11k_wmi_cmd_send(wmi, skb, offchan_data ? WMI_OFFCHAN_DATA_TX_SEND_CMDID : WMI_MGMT_TX_SEND_CMDID);"
    if send_cmd_old not in wmi_txt:
        raise SystemExit("WMI_MGMT_TX_SEND_CMDID call not found in wmi.c")
    wmi_txt = wmi_txt.replace(send_cmd_old, send_cmd_new, 1)

    comp_old = "\tdma_unmap_single(ar->ab->dev, skb_cb->paddr, msdu->len, DMA_TO_DEVICE);"
    comp_new = (
        "\tdma_unmap_single(ar->ab->dev, skb_cb->paddr, msdu->len, DMA_TO_DEVICE);\n"
        "\tif (skb_cb->vif && skb_cb->vif->type == NL80211_IFTYPE_P2P_DEVICE) {\n"
        "\t\textern void nw_awdl_mgmt_tx_compl_hook(u32 status, const u8 *frame, u32 len);\n"
        "\t\tnw_awdl_mgmt_tx_compl_hook(tx_compl_param->status, msdu->data, msdu->len);\n"
        "\t}"
    )
    if comp_old not in wmi_txt:
        raise SystemExit("wmi_process_mgmt_tx_comp anchor not found in wmi.c")
    wmi_txt = wmi_txt.replace(comp_old, comp_new, 1)

    rx_old = "\tieee80211_rx_ni(ar->hw, skb);"
    rx_new = (
        "\t{\n"
        "\t\textern int nw_awdl_bridge_is_active(void);\n"
        "\t\textern int nw_awdl_is_action_frame(const u8 *frame, size_t len);\n"
        "\t\textern int nw_awdl_mgmt_rx_hook(const u8 *frame, size_t len, u32 freq_mhz, s8 rssi);\n"
        "\t\tif (nw_awdl_bridge_is_active() && nw_awdl_is_action_frame(skb->data, skb->len))\n"
        "\t\t\tnw_awdl_mgmt_rx_hook(skb->data, skb->len, status->freq, status->signal);\n"
        "\t}\n"
        "\tieee80211_rx_ni(ar->hw, skb);"
    )
    if rx_old not in wmi_txt:
        raise SystemExit("ath11k_mgmt_rx_event ieee80211_rx_ni anchor not found in wmi.c")
    wmi_txt = wmi_txt.replace(rx_old, rx_new, 1)

    scan_old = (
        "\tcase WMI_SCAN_EVENT_FOREIGN_CHAN:\n"
        "\t\tath11k_wmi_event_scan_foreign_chan(ar, scan_ev.channel_freq);\n"
        "\t\tbreak;"
    )
    scan_new = (
        "\tcase WMI_SCAN_EVENT_FOREIGN_CHAN:\n"
        "\t\tath11k_wmi_event_scan_foreign_chan(ar, scan_ev.channel_freq);\n"
        "\t\tif (ar->scan.is_roc) {\n"
        "\t\t\textern void nw_awdl_scan_event_hook(u32 freq_mhz, int is_foreign_chan, int is_completed, int is_error);\n"
        "\t\t\tnw_awdl_scan_event_hook(scan_ev.channel_freq, 1, 0, 0);\n"
        "\t\t}\n"
        "\t\tbreak;"
    )
    if scan_old not in wmi_txt:
        raise SystemExit("WMI_SCAN_EVENT_FOREIGN_CHAN anchor not found in wmi.c")
    wmi_txt = wmi_txt.replace(scan_old, scan_new, 1)

    scan_done_old = (
        "\tcase WMI_SCAN_EVENT_COMPLETED:\n"
        "\t\tath11k_wmi_event_scan_completed(ar);\n"
        "\t\tbreak;"
    )
    scan_done_new = (
        "\tcase WMI_SCAN_EVENT_COMPLETED: {\n"
        "\t\tbool was_roc = ar->scan.is_roc;\n"
        "\t\tath11k_wmi_event_scan_completed(ar);\n"
        "\t\tif (was_roc) {\n"
        "\t\t\textern void nw_awdl_scan_event_hook(u32 freq_mhz, int is_foreign_chan, int is_completed, int is_error);\n"
        "\t\t\tnw_awdl_scan_event_hook(scan_ev.channel_freq, 0, 1, 0);\n"
        "\t\t}\n"
        "\t\tbreak;\n"
        "\t}"
    )
    if scan_done_old not in wmi_txt:
        raise SystemExit("WMI_SCAN_EVENT_COMPLETED anchor not found in wmi.c")
    wmi_txt = wmi_txt.replace(scan_done_old, scan_done_new, 1)

    ev_old = "\tcase WMI_MGMT_TX_COMPLETION_EVENTID:\n\t\tath11k_mgmt_tx_compl_event(ab, skb);"
    ev_new = "\tcase WMI_MGMT_TX_COMPLETION_EVENTID:\n\tcase WMI_OFFCHAN_DATA_TX_COMPLETION_EVENTID:\n\t\tath11k_mgmt_tx_compl_event(ab, skb);"
    if ev_old not in wmi_txt:
        raise SystemExit("WMI_MGMT_TX_COMPLETION_EVENTID switch anchor not found in wmi.c")
    wmi_txt = wmi_txt.replace(ev_old, ev_new, 1)

    p_wmi = staged_dir / "wmi.c"
    p_wmi.write_text(wmi_txt)
    overrides["wmi.c"] = p_wmi
    return overrides


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('module', type=Path)
    ap.add_argument('output', type=Path)
    ap.add_argument('--target', default='arm64e-apple-ios27.0.0')
    args = ap.parse_args()
    module, out = args.module.resolve(), args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    subprocess.run(['python3', str(module / 'tools/prepare-ath11k.py')], check=True)
    subprocess.run(['bash', str(module / 'tools/prepare.sh')], check=True)
    clang = subprocess.check_output(['xcrun', '-f', 'clang'], text=True).strip()
    res = subprocess.check_output([clang, '-print-resource-dir'], text=True).strip() + '/include'
    flags = ['-target', args.target, '-mkernel', '-O2', '-g0', '-ffreestanding', '-fno-builtin', '-fno-common',
             '-fno-strict-aliasing', '-fwrapv', '-fno-stack-protector', '-mgeneral-regs-only', '-std=gnu11',
             '-Wno-error', '-Wno-incompatible-pointer-types', '-w', '-DCONFIG_ATH11K=1', '-DCONFIG_ATH11K_AHB=1',
             '-DCONFIG_ATH11K_DEBUG=1', '-DNW_PLATFORM_AHB=1', '-DCONFIG_CFG80211=1', '-DCONFIG_MAC80211=1', '-DCONFIG_MAC80211_STA_HASH_MAX_SIZE=0', '-DCONFIG_MAC80211_RC_DEFAULT=""',
             '-nostdinc', '-isystem', str(module / 'shim/libc'), '-isystem', res, '-include', 'lx_pci.h',
             '-I', str(module / 'shim/include'), '-I', str(module / 'include'), '-I', str(module / 'out/pinned'),
             '-I', str(module / 'out/ath11k-src'), '-I', str(module / 'out'), '-I', str(module / 'out/mac80211'), '-I', str(module / 'out/cfg80211'), '-I', str(module / 'out/crypto'), '-I', str(module / 'shim/crypto'), '-I', str(module)]
    skip = {'src/nw_mhi.c', 'src/nw_pci.c', 'src/nw_qrtr_mhi.c', 'src/nw_debug.c'}
    sources = []
    for line in (module / 'tools/sources.txt').read_text().splitlines():
        line = line.strip()
        if not line or line.startswith('#') or line in skip: continue
        if line.startswith('ath12k:') or line.startswith('mhi:'): continue
        tree, _, name = line.partition(':') if ':' in line else ('', '', line)
        if tree == 'qmi':
            base = module / 'deps/linux/drivers/soc/qcom'
        elif tree == 'generated':
            base = module / 'out'
        elif tree in ('mac80211', 'cfg80211', 'crypto'):
            base = module / 'out' / tree
        else:
            base = module
        sources.append(base / name)
    ath = json.loads((module / 'out/ath11k-identity.json').read_text())
    ath_src = module / 'out/ath11k-src'
    aligned_rx = stage_rx_alignment(ath_src / 'dp_rx.c', out)
    awdl_overrides = stage_ath11k_awdl(ath_src, out)
    awdl_overrides['dp_rx.c'] = aligned_rx
    sources += [awdl_overrides.get(n, ath_src / n) for n in ath['sources']]
    sources.append(module / 'out/ath11k-src/reg.c')
    # The board's ring inventory now lives in the module (src/nw_diag_ahb.c), so
    # the stack owns the diagnostics the ABI publishes and the board only calls
    # nw_wifi_ring_state().
    missing = [str(source) for source in sources if not source.is_file()]
    if missing:
        raise SystemExit("missing ath11k build sources: " + ", ".join(missing))
    def object_name(src):
        parts = src.parts
        for tag, prefix in (('ath11k-src', 'ath11k_'), ('mac80211', 'mac80211_'), ('cfg80211', 'cfg80211_'), ('crypto', 'crypto_')):
            if tag in parts: return prefix + src.stem + '.o'
        return src.stem + '.o'
    for stale in out.glob('*.o'):
        stale.unlink()
    def build(src):
        obj = out / object_name(src)
        extra = ['-I', str(module / 'out/cfg80211')] if src.name == 'nw_cfg80211_native.c' else []
        r = subprocess.run([clang, *extra, *flags, '-c', str(src), '-o', str(obj)], capture_output=True, text=True)
        return src, obj, r
    with ThreadPoolExecutor(8) as pool:
        results = list(pool.map(build, sources))
    failed = [(s, r) for s, _, r in results if r.returncode]
    for s, r in failed[:12]:
        print(s.name, 'FAILED:', next((l for l in r.stderr.splitlines() if 'error:' in l), r.stderr[:160]))
    if failed:
        raise SystemExit(f"ath11k compilation failed for {len(failed)} source files")
    objs = [o for _, o, r in results if not r.returncode]
    keep = {'_nw_ahb_start', '_nw_ahb_stop', '_nw_ahb_qrtr_input', '_nw_ahb_qrtr_down', '_nw_ahb_qrtr_up',
            '_lx_plat', '_lx_pump', '_lx_irq_raise', '_lx_irq_polling', '_ath11k_debug_mask',
            '_nw_wifi_start', '_nw_wifi_step', '_nw_wifi_stop', '_nw_wifi_stats', '_nw_wifi_set_events',
            '_nw_wifi_scan', '_nw_wifi_bss_count', '_nw_wifi_bss_get', '_nw_wifi_connect', '_nw_wifi_disconnect',
            '_nw_wifi_tx', '_nw_wifi_status_get', '_nw_wifi_where', '_nw_wifi_tx_reasons',
            # Station boundary the board drives from its worker (nw_mainline.c is
            # now part of the stack): init/run/poll/pending plus the station calls.
            '_nw_mainline_init', '_nw_mainline_run', '_nw_mainline_poll', '_nw_mainline_pending',
            '_nw_mainline_shutdown', '_nw_mainline_rate_update', '_nw_mainline_signal_update',
            '_nw_wifi_tx_packet', '_nw_wifi_stats', '_nw_wifi_hw_ready', '_nw_cfg80211_primary',
            '_nw_cfg80211_selftest_scan',
            # The board starts the stack itself: cfg80211/mac80211 initcalls and the
            # root device they publish into (see WifiAth11k.cpp).
            '_lx_root_init', '_lx_root_device', '_lx_init_cfg80211_init', '_lx_init_ieee80211_init', '_lx_init_regulatory_init_db',
            # Control endpoint: the board's native socket calls these and the
            # station layer polls the queue. nw_control.c holds them behind the
            # transport installed before cfg80211's nl80211_init binds dispatch.
            '_nw_wifi_control_transport_set', '_nw_wifi_control_bind', '_nw_wifi_control_attach',
            '_nw_wifi_control_detach', '_nw_wifi_control_receive', '_nw_wifi_control_writable',
            '_nw_wifi_control_publish', '_nw_wifi_control_poll', '_nw_wifi_control_pending',
            '_nw_wifi_control_stats_get', '_nw_wifi_control_shutdown',
            # Worker boundary for the module's own lifecycle (nw_wifi.c built for
            # NW_PLATFORM_AHB) and the receiver/transmit diagnostics WifiNet reads.
            '_nw_wifi_poll', '_nw_wifi_wait_ms', '_nw_wifi_irq_mode', '_nw_wifi_irq_pending',
            '_nw_wifi_ring_state', '_nw_wifi_rx_state', '_nw_wifi_link_state',
            # Board-visible lifecycle state and the wire codec the board's
            # control self-test builds its INFO request with. Every symbol the
            # board references must keep its name: objcopy renames the rest to
            # _nwk* and only module-internal references follow that rename.
            '_nw_wifi_set_platform', '_nw_board', '_nw_control_begin', '_nw_control_decode',
            # The network side (WifiNet.cpp) is part of the same archive and calls
            # these across objects; they must keep their names too.
            '_nw_wifi_buffer_stats_get', '_nw_wifi_power', '_nw_wifi_power_pending',
            '_nw_wifi_teardown_pending', '_nw_wifi_tx_packet_ex', '_nw_mainline_next_wait_ms',
            # Software AWDL / AirDrop ABI symbols used by WifiAwdl.cpp & WifiNet.cpp
            '_nw_wifi_awdl_set_events', '_nw_wifi_awdl_configure', '_nw_wifi_awdl_tx',
            '_nw_wifi_awdl_status_get', '_nw_wifi_awdl_set_chanseq', '_nw_wifi_awdl_sleep_quiesce',
            '_nw_wifi_awdl_tx_action', '_nw_wifi_awdl_set_service_tlvs',
            # Board thread housekeeping: the receive rings must be replenished while
            # the port has no data path interrupt (see dp_rx.c).
            '_ath11k_dp_rx_poll_replenish'}
    names = set()
    for o in objs:
        for line in subprocess.check_output(['llvm-nm', '-g', '--defined-only', str(o)], text=True).splitlines():
            fields = line.split()
            if len(fields) == 3 and fields[2] not in keep: names.add(fields[2])
    mapping = out / 'rename.txt'
    mapping.write_text(''.join(f'{n} _nwk{n}\n' for n in sorted(names)))
    for o in objs:
        subprocess.run(['llvm-objcopy', '--redefine-syms=' + str(mapping), str(o)], check=True)
    report = {'built': len(objs), 'total': len(sources), 'failed': [str(s) for s, _ in failed],
              'objects': [str(o) for o in objs], 'renamed_globals': len(names), 'linked_backend': False, 'hardware_verified': False}
    report['diag_source_sha256'] = hashlib.sha256((module / 'src/nw_diag_ahb.c').read_bytes()).hexdigest()
    report['lifecycle_source_sha256'] = hashlib.sha256((module / 'src/nw_wifi.c').read_bytes()).hexdigest()
    report['rx_alignment'] = {
        'base_sha256': hashlib.sha256((ath_src / 'dp_rx.c').read_bytes()).hexdigest(),
        'staged_sha256': hashlib.sha256(aligned_rx.read_bytes()).hexdigest(),
        'object_sha256': hashlib.sha256((out / 'ath11k_dp_rx.o').read_bytes()).hexdigest(),
    }
    (out / 'build-report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f'ath11k stack: {len(objs)}/{len(sources)} objects')
if __name__ == '__main__':
    main()
