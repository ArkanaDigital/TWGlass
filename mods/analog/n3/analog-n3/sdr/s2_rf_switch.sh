#!/system/bin/sh
# s2_rf_switch.sh — 100% On-Device Volatile Analog RF Setup & Stock Revert
#
# Runs completely standalone inside DJI Goggles 3 (e3t_zv902) or Goggles N3 (e3t_zv300)
# with ZERO PC/USB host required and ZERO writes to /vendor or /system.
#
# Usage (on goggles):
#   /system/bin/sh /data/local/tmp/odji/s2_rf_switch.sh setup
#   /system/bin/sh /data/local/tmp/odji/s2_rf_switch.sh revert
#   /system/bin/sh /data/local/tmp/odji/s2_rf_switch.sh status
#
# Writes live popup progress to $ODJI_T/rfpu (STATE|PCT|LINE1|LINE2)
# which mod_sdr_view.so renders as a centered modal overlay inside dji_glasses.
#
# STRICTLY RECEIVE ONLY. 100% volatile RAM only — cancelling out or rebooting
# the goggles completely clears the analog image and restores stock DJI O4 RF.

ODJI_DIR="/data/local/tmp/odji"
VENDOR_ODJI="/vendor/odji"
# Helpers: /vendor/odji (G3 installer), then flat /vendor (N3: dji_services cannot exec from /data, and N3
# /vendor only takes flat files), then /data/local/tmp (root shell sessions).
if [ -x "$VENDOR_ODJI/die_probe" ]; then
    DIE_PROBE="$VENDOR_ODJI/die_probe"
elif [ -x "/vendor/die_probe" ]; then
    DIE_PROBE="/vendor/die_probe"
else
    DIE_PROBE="/data/local/tmp/die_probe"
fi
if [ -x "$VENDOR_ODJI/s2_usb3_ctl" ]; then
    USB3_CTL="$VENDOR_ODJI/s2_usb3_ctl"
elif [ -x "/vendor/s2_usb3_ctl" ]; then
    USB3_CTL="/vendor/s2_usb3_ctl"
else
    USB3_CTL="/data/local/tmp/s2_usb3_ctl"
fi
# N3 0900: su:s0 is denied all access to tmpfs /tmp, so shared state lives in ODJI_T on /data.
ODJI_T="/data/local/tmp/o"
mkdir -p "$ODJI_T" 2>/dev/null && chmod 777 "$ODJI_T" 2>/dev/null || true
POPUP_FILE="$ODJI_T/rfpu"
POPUP_TMP="$ODJI_T/rfpu.tmp"
UART_LOG="$ODJI_T/lk-uart.log"
LOCK_DIR="$ODJI_T/rf-switch.lock"
LOG_FILE="$ODJI_DIR/rf-switch.log"

UART_PID=""
LOCK_HELD=0

mkdir -p "$ODJI_DIR" 2>/dev/null || true

log_msg() {
    printf '[rf-switch] %s\n' "$1" >> "$LOG_FILE" 2>/dev/null || true
    printf '[rf-switch] %s\n' "$1"
}

popup_set() {
    # $1=STATE (SETUP|REVERT|DONE|ERROR) $2=PCT $3=LINE1 $4=LINE2
    printf '%s|%s|%s|%s\n' "$1" "$2" "$3" "$4" > "$POPUP_TMP" 2>/dev/null || return 0
    mv -f "$POPUP_TMP" "$POPUP_FILE" 2>/dev/null || true
}

popup_clear() {
    rm -f "$POPUP_FILE" "$POPUP_TMP" 2>/dev/null || true
}

stop_uart_reader() {
    if [ -n "$UART_PID" ]; then
        kill "$UART_PID" 2>/dev/null || true
        wait "$UART_PID" 2>/dev/null || true
        UART_PID=""
    fi
}

cleanup_all() {
    stop_uart_reader
    if [ "$LOCK_HELD" -eq 1 ]; then
        rm -rf "$LOCK_DIR" 2>/dev/null || true
        LOCK_HELD=0
    fi
}

trap 'cleanup_all' EXIT INT TERM

acquire_lock() {
    if mkdir "$LOCK_DIR" 2>/dev/null; then
        echo "$$" > "$LOCK_DIR/pid" 2>/dev/null || true
        LOCK_HELD=1
        return 0
    fi
    # Check for stale lock
    old_pid="$(cat "$LOCK_DIR/pid" 2>/dev/null || true)"
    if [ -n "$old_pid" ] && ! kill -0 "$old_pid" 2>/dev/null; then
        rm -rf "$LOCK_DIR" 2>/dev/null || true
        if mkdir "$LOCK_DIR" 2>/dev/null; then
            echo "$$" > "$LOCK_DIR/pid" 2>/dev/null || true
            LOCK_HELD=1
            return 0
        fi
    fi
    log_msg "another rf-switch operation is already running (pid=$old_pid)"
    return 1
}

find_usb_devnode() {
    want_v="$1"
    want_p="$2"
    tries="$3" # each try = 250 ms
    i=0
    while [ "$i" -lt "$tries" ]; do
        for d in /sys/bus/usb/devices/*; do
            [ -f "$d/idVendor" ] || continue
            v="$(cat "$d/idVendor" 2>/dev/null || true)"
            p="$(cat "$d/idProduct" 2>/dev/null || true)"
            if [ "$v" = "$want_v" ] && [ "$p" = "$want_p" ]; then
                b="$(cat "$d/busnum" 2>/dev/null || true)"
                a="$(cat "$d/devnum" 2>/dev/null || true)"
                if [ -n "$b" ] && [ -n "$a" ]; then
                    printf '/dev/bus/usb/%03d/%03d\n' "$b" "$a"
                    return 0
                fi
            fi
        done
        usleep 250000 2>/dev/null || sleep 1
        i=$((i + 1))
    done
    return 1
}

pulse_gpio0_reset() {
    if [ ! -e /sys/class/gpio/gpio0/value ]; then
        echo 0 > /sys/class/gpio/export 2>/dev/null || true
        echo out > /sys/class/gpio/gpio0/direction 2>/dev/null || true
    fi
    echo 0 > /sys/class/gpio/gpio0/value 2>/dev/null || return 1
    usleep 30000 2>/dev/null || sleep 1
    echo 1 > /sys/class/gpio/gpio0/value 2>/dev/null || return 1
    return 0
}

uart_log_size() {
    stat -c %s "$UART_LOG" 2>/dev/null || echo 0
}

lk_start_uart() {
    rm -f "$UART_LOG"
    : > "$UART_LOG"
    stty -F /dev/ttyS1 921600 raw -echo -iuclc 2>/dev/null || true
    cat /dev/ttyS1 >> "$UART_LOG" 2>/dev/null &
    UART_PID=$!
    usleep 250000 2>/dev/null || sleep 1
}

lk_send_cmd() {
    cmd="$1"
    wait_us="${2:-200000}"
    off="$(uart_log_size)"
    printf '%s\r' "$cmd" > /dev/ttyS1 2>/dev/null || return 1
    usleep "$wait_us" 2>/dev/null || sleep 1
    tail -c "+$((off + 1))" "$UART_LOG" 2>/dev/null || true
}

lk_sync_prompt() {
    tries=0
    while [ "$tries" -lt 6 ]; do
        out="$(lk_send_cmd "" 250000)"
        case "$out" in
            *"]"*) return 0 ;;
        esac
        tries=$((tries + 1))
    done
    return 1
}

do_hw_revert() {
    rm -f "$ODJI_T/canvas" "$ODJI_T/canvas.tmp" 2>/dev/null || true
    setprop dji.sdrs_agent_service 0 2>/dev/null || true
    usleep 400000 2>/dev/null || sleep 1
    pulse_gpio0_reset || true
    usleep 300000 2>/dev/null || sleep 1
    setprop dji.sdrs_agent_service 1 2>/dev/null || true
    # Wait up to 14s for stock 2ca3:1020
    if node="$(find_usb_devnode 2ca3 1020 56)"; then
        log_msg "stock Sparrow2 2ca3:1020 restored at $node"
        return 0
    fi
    log_msg "warning: timed out waiting for stock 2ca3:1020"
    return 1
}

cmd_status() {
    if [ -x "$USB3_CTL" ] && "$USB3_CTL" ping >/dev/null 2>&1; then
        echo "ANALOG_HOOKED"
        return 0
    fi
    if find_usb_devnode 2ca3 1020 1 >/dev/null 2>&1; then
        echo "STOCK_DIGITAL"
        return 0
    fi
    echo "OFFLINE"
    return 1
}

cmd_revert() {
    acquire_lock || return 1
    log_msg "=== REVERT to stock DJI O4 digital RF ==="
    popup_set "REVERT" "20" "REVERTING TO STOCK DIGITAL RF..." "STOPPING ANALOG RECEIVER"
    rm -f "$ODJI_T/canvas" "$ODJI_T/canvas.tmp" 2>/dev/null || true
    setprop dji.sdrs_agent_service 0 2>/dev/null || true
    usleep 400000 2>/dev/null || sleep 1

    popup_set "REVERT" "50" "REVERTING TO STOCK DIGITAL RF..." "WIPING VOLATILE RF RAM (HW RESET)"
    pulse_gpio0_reset || true
    usleep 300000 2>/dev/null || sleep 1

    popup_set "REVERT" "75" "REVERTING TO STOCK DIGITAL RF..." "RESTARTING STOCK DJI O4 DIGITAL LINK"
    setprop dji.sdrs_agent_service 1 2>/dev/null || true

    if node="$(find_usb_devnode 2ca3 1020 56)"; then
        log_msg "revert OK: stock 2ca3:1020 at $node"
        popup_set "DONE" "100" "STOCK DIGITAL RF RESTORED" "VOLATILE ANALOG IMAGE CLEARED"
        sleep 1
        usleep 500000 2>/dev/null || true
        popup_clear
        return 0
    fi

    log_msg "revert warning: 2ca3:1020 not seen within 14s"
    popup_set "ERROR" "0" "REVERT TIMEOUT" "REBOOT GOGGLES FOR STOCK DIGITAL RF"
    sleep 2
    popup_clear
    return 1
}

fail_and_revert() {
    reason="$1"
    log_msg "SETUP ERROR: $reason -> auto-reverting to stock"
    stop_uart_reader
    popup_set "ERROR" "0" "ANALOG RF SETUP FAILED" "AUTO-REVERTING TO STOCK DIGITAL RF..."
    do_hw_revert || true
    sleep 2
    popup_clear
    return 1
}

cmd_setup() {
    acquire_lock || return 1
    log_msg "=== SETUP volatile Analog RF image ==="

    # Fast path: hook already active in Sparrow2 RAM
    if [ -x "$USB3_CTL" ] && "$USB3_CTL" ping >/dev/null 2>&1; then
        log_msg "Sparrow2 analog RX hook already active"
        popup_set "DONE" "100" "ANALOG SOURCE READY" "VOLATILE RF IMAGE ALREADY ACTIVE"
        usleep 700000 2>/dev/null || sleep 1
        popup_clear
        return 0
    fi

    # Detect target goggles hardware profile
    prod="$(getprop ro.product.device 2>/dev/null || true)"
    case "$prod" in
        e3t_zv902)
            HOOK_BIN="$VENDOR_ODJI/s2_ap_hook_g3.bin"
            [ -f "$HOOK_BIN" ] || HOOK_BIN="$ODJI_DIR/s2_ap_hook_g3.bin"
            [ -f "$HOOK_BIN" ] || HOOK_BIN="/data/local/tmp/s2_ap_hook.bin"
            OMC_CHECK_ADDR="0x894"
            OMC_SLOT="0x898"
            EXPECTED_OMC="0000a625"
            L1C_CHECK_ADDR="0x71047084"
            PROFILE_NAME="Goggles 3"
            ;;
        e3t_zv300)
            HOOK_BIN=""
            if [ -f "$ODJI_DIR/n3_cp" ]; then
                for p in "$VENDOR_ODJI/s2_ap_hook_cp.bin" "$ODJI_DIR/s2_ap_hook_cp.bin" "/data/local/tmp/s2_ap_hook_cp.bin"; do
                    if [ -f "$p" ]; then HOOK_BIN="$p"; break; fi
                done
                if [ -n "$HOOK_BIN" ]; then
                    log_msg "N3CP using CP-enabled AP hook: $HOOK_BIN"
                else
                    log_msg "N3CP warning: s2_ap_hook_cp.bin not found, falling back to s2_ap_hook.bin"
                fi
            fi
            [ -n "$HOOK_BIN" ] || HOOK_BIN="$VENDOR_ODJI/s2_ap_hook.bin"
            [ -f "$HOOK_BIN" ] || HOOK_BIN="$ODJI_DIR/s2_ap_hook.bin"
            [ -f "$HOOK_BIN" ] || HOOK_BIN="/data/local/tmp/s2_ap_hook.bin"
            OMC_CHECK_ADDR="0x88c"
            OMC_SLOT="0x890"
            EXPECTED_OMC="00028781"
            L1C_CHECK_ADDR="0x71047e3c"
            PROFILE_NAME="Goggles N3"
            ;;
        *)
            fail_and_revert "unsupported device: $prod"
            return 1
            ;;
    esac

    if [ ! -x "$DIE_PROBE" ]; then
        fail_and_revert "missing $DIE_PROBE"
        return 1
    fi
    if [ ! -f "$HOOK_BIN" ]; then
        fail_and_revert "missing $HOOK_BIN"
        return 1
    fi

    hook_sz="$(stat -c %s "$HOOK_BIN" 2>/dev/null || echo 0)"
    if [ "$hook_sz" -lt 256 ] || [ "$hook_sz" -gt 24576 ]; then
        fail_and_revert "invalid hook size: $hook_sz"
        return 1
    fi
    copy_sz=$(( (hook_sz + 4095) & ~4095 ))
    copy_hex="$(printf '0x%x' "$copy_sz")"
    log_msg "profile=$PROFILE_NAME ($prod) hook=$HOOK_BIN (${hook_sz}B -> $copy_hex)"

    popup_set "SETUP" "8" "SETTING UP ANALOG RF..." "STOPPING STOCK DIGITAL AGENT (RAM ONLY)"
    setprop dji.sdrs_agent_service 0 2>/dev/null || true
    usleep 600000 2>/dev/null || sleep 1

    popup_set "SETUP" "16" "SETTING UP ANALOG RF..." "RESETTING SPARROW2 TO BOOTROM"
    pulse_gpio0_reset || { fail_and_revert "gpio0 reset failed"; return 1; }
    br_node="$(find_usb_devnode 2ca3 0040 32)" || { fail_and_revert "BootROM 2ca3:0040 timeout"; return 1; }
    log_msg "BootROM at $br_node"

    popup_set "SETUP" "24" "SETTING UP ANALOG RF..." "LOADING SPARROW2 LK BOOTLOADER"
    out="$(DIE_PROBE_ALLOW_SEND=1 "$DIE_PROBE" "$br_node" brload /vendor/modem_firmware/sparrow2/bootarea.img 2>&1)"
    case "$out" in
        *"brload OK"*) ;;
        *) fail_and_revert "brload failed: $out"; return 1 ;;
    esac

    lk_node="$(find_usb_devnode 18d1 d00d 32)" || { fail_and_revert "LK 18d1:d00d timeout"; return 1; }
    log_msg "LK fastboot at $lk_node"

    popup_set "SETUP" "32" "SETTING UP ANALOG RF..." "SYNCING SPARROW2 LK CONSOLE"
    lk_start_uart
    lk_sync_prompt || { fail_and_revert "LK UART prompt sync failed"; return 1; }
    lk_send_cmd "mb 0x6110bcc9 0x57" 200000 >/dev/null

    # Stage all 12 stock images into volatile Sparrow2 RAM.
    # On Goggles 3, DJI hardlinks /vendor/modem_firmware/sparrow2/*.img to whichever
    # aircraft the user last selected (O4 Lite, O4 Pro, Avata 2, O3, Neo, etc.), each
    # with different ap/cp/l1c layouts. Always stage our verified za530_lite set for
    # volatile Analog RX when present; reverting to digital still boots the user's
    # active aircraft from /vendor/modem_firmware/sparrow2/ untouched.
    MODEM_DIR="/vendor/modem_firmware/sparrow2"
    MODEM_SET="$MODEM_DIR"
    if [ "$prod" = "e3t_zv902" ] && \
       [ -f "$MODEM_DIR/za530_lite/ap.img" ] && \
       [ -f "$MODEM_DIR/za530_lite/l1c.img" ] && \
       [ -f "$MODEM_DIR/za530_lite/cp.img" ]; then
        MODEM_SET="$MODEM_DIR/za530_lite"
    fi
    log_msg "modem_set=$MODEM_SET"
    stage_idx=0
    for spec in \
        "modem-pub_key:$MODEM_DIR/bootarea.img" \
        "modem-sparrow-scp:$MODEM_SET/scp.img" \
        "modem-sparrow-info:/cali/sdr/nvram/share_info.bin" \
        "modem-sparrow-amt:/cali/sdr/nvram/amt.bin" \
        "modem-sparrow-pwr:$MODEM_SET/pwr.bin" \
        "modem-sparrow-cpnvram:/cali/sdr/nvram/cp_nvram.bin" \
        "modem-sparrow-rfnvram:/cali/sdr/nvram/rf_nvram.bin" \
        "modem-sparrow-ipc:$MODEM_SET/ipc.bin" \
        "modem-sparrow-dsp:$MODEM_SET/dsp.img" \
        "modem-sparrow-l1c:$MODEM_SET/l1c.img" \
        "modem-sparrow-cp:$MODEM_SET/cp.img" \
        "modem-sparrow-ap:$MODEM_SET/ap.img"
    do
        stage_idx=$((stage_idx + 1))
        part="${spec%%:*}"
        img="${spec#*:}"
        pct=$((34 + stage_idx * 3))
        popup_set "SETUP" "$pct" "SETTING UP ANALOG RF..." "STAGING VOLATILE FIRMWARE ($stage_idx/12)"
        out="$(DIE_PROBE_ALLOW_SEND=1 "$DIE_PROBE" "$lk_node" fbflash "$part" "$img" 2>&1)"
        case "$out" in
            *OKAY*) ;;
            *) fail_and_revert "fbflash $part failed: $out"; return 1 ;;
        esac
    done
    log_msg "all 12 stock images staged"

    lk_sync_prompt || { fail_and_revert "LK prompt lost after staging"; return 1; }

    popup_set "SETUP" "74" "SETTING UP ANALOG RF..." "VERIFYING & LOADING VOLATILE RX HOOK"
    pre="$(lk_send_cmd "dw $OMC_CHECK_ADDR 8" 250000)"
    if ! printf '%s' "$pre" | grep -qi "$EXPECTED_OMC"; then
        fail_and_revert "OMC slot check failed at $OMC_CHECK_ADDR (expected $EXPECTED_OMC): $pre"
        return 1
    fi

    out="$(DIE_PROBE_ALLOW_SEND=1 "$DIE_PROBE" "$lk_node" fbdownload "$HOOK_BIN" 2>&1)"
    case "$out" in
        *OKAY*) ;;
        *) fail_and_revert "fbdownload hook failed: $out"; return 1 ;;
    esac
    lk_sync_prompt || { fail_and_revert "LK prompt lost after fbdownload"; return 1; }

    lk_send_cmd "mc 0x61128000 0x51000 $copy_hex" 250000 >/dev/null
    lk_send_cmd "mw $OMC_SLOT 0x00051001" 200000 >/dev/null

    if [ "${ODJI_PEEK:-0}" != "1" ]; then
    # Expand L1C calibrated Band 4 in volatile RAM to 5470.5-5969.5 MHz (RX only)
    popup_set "SETUP" "80" "SETTING UP ANALOG RF..." "EXPANDING 5.8 GHZ ANALOG RX BAND"
    pre_l1c="$(lk_send_cmd "dw $L1C_CHECK_ADDR 4" 250000)"
    if printf '%s' "$pre_l1c" | grep -qi "0a8009eb"; then
        if [ "$prod" = "e3t_zv902" ]; then
            lk_send_cmd "mw 0x71047078 0x00000000" 60000 >/dev/null
            lk_send_cmd "mw 0x71047084 0x0adf08ec" 60000 >/dev/null
            lk_send_cmd "mw 0x71047088 0x00537924" 60000 >/dev/null
            lk_send_cmd "mw 0x71047090 0x00000000" 60000 >/dev/null
            lk_send_cmd "mw 0x710493f4 0x00000888" 60000 >/dev/null
            lk_send_cmd "mw 0x710493f8 0x000008ec" 60000 >/dev/null
            lk_send_cmd "mw 0x71049408 0x01f40000" 60000 >/dev/null
            lk_send_cmd "mw 0x7104940c 0x02270000" 60000 >/dev/null
            # Lock G3 L1C2 idle scan state permanently in rx_state==2 (100% continuous 5.8 GHz RX,
            # eliminates 320ms/480ms mute window -> enables 50/60 FPS low-latency analog video!)
            pre_l1c2="$(lk_send_cmd "dw 0x7302a860 1" 200000)"
            if printf '%s' "$pre_l1c2" | grep -qi "faf1fbb2"; then
                lk_send_cmd "mw 0x7302a710 0x0a02f04f" 60000 >/dev/null
                lk_send_cmd "mw 0x7302a798 0xf04f1012" 60000 >/dev/null
                lk_send_cmd "mw 0x7302a79c 0x98260a02" 60000 >/dev/null
                lk_send_cmd "mw 0x7302a860 0x0a02f04f" 60000 >/dev/null
                lk_send_cmd "mw 0x7302a890 0xd10fa00e" 60000 >/dev/null
                log_msg "L1C2 continuous 5.8 GHz RX lock applied (rx_state=2 100%)"
            fi
            # Suppress L1C2 -> Eagle DSP O4 preamble-search IPC (0x730572e4: bl 0x73062822 -> nop; nop).
            # Prevents Eagle DSP false-triggering on strong analog VTX / 5 GHz WiFi signals and
            # seizing the RX front-end for 6 ms (PBCH / 2x CCH0 + 1x SCH0), while keeping L1C
            # 1 ms tick, RXDFE, and all cold DMA arms 100% intact.
            pre_dspipc="$(lk_send_cmd "dw 0x730572e4 1" 150000)"
            if printf '%s' "$pre_dspipc" | grep -qi "fa9df00b"; then
                lk_send_cmd "mw 0x730572e4 0xbf00bf00" 60000 >/dev/null
                log_msg "L1C2 Eagle DSP preamble-search IPC suppressed (zero 6ms RX seizes)"
            fi
            # Load volatile Sparrow2 CP (624 MHz Cortex-M7 r1p2) 15.36 MSPS DSP offload hook into
            # zero-wait-state CP ITCM (0x7006e500..0x7006ffff, 6,912 B free past cp.bin end @ 0x6e490)!
            CP_BIN="$VENDOR_ODJI/s2_cp_hook_g3.bin"
            [ -f "$CP_BIN" ] || CP_BIN="$ODJI_DIR/s2_cp_hook_g3.bin"
            [ -f "$CP_BIN" ] || CP_BIN="/data/local/tmp/s2_cp_hook_g3.bin"
            if [ -f "$CP_BIN" ]; then
                cp_sz="$(stat -c %s "$CP_BIN" 2>/dev/null || echo 0)"
                pre_cp="$(lk_send_cmd "dw 0x70004118 4" 200000)"
                if [ "$cp_sz" -ge 128 ] && [ "$cp_sz" -le 6912 ] && printf '%s' "$pre_cp" | grep -qi "e7fdbf30"; then
                    popup_set "SETUP" "83" "SETTING UP ANALOG RF..." "LOADING 624 MHZ CP DSP HOOK (15.36M)"
                    cp_copy_sz=$(( (cp_sz + 31) & ~31 ))
                    cp_copy_hex="$(printf '0x%x' "$cp_copy_sz")"
                    cp_dl="$(DIE_PROBE_ALLOW_SEND=1 "$DIE_PROBE" "$lk_node" fbdownload "$CP_BIN" 2>&1)"
                    case "$cp_dl" in
                        *OKAY*)
                            lk_sync_prompt >/dev/null 2>&1 || true
                            lk_send_cmd "mc 0x61128000 0x7006e500 $cp_copy_hex" 250000 >/dev/null
                            lk_send_cmd "mw 0x611ff000 0x00000000" 60000 >/dev/null
                            lk_send_cmd "mw 0x611ff050 0x00000000" 60000 >/dev/null
                            lk_send_cmd "mw 0x611ff054 0x00000000" 60000 >/dev/null
                            lk_send_cmd "mw 0x70004118 0xb9f2f06a" 150000 >/dev/null
                            log_msg "CP 624MHz DSP hook staged ($CP_BIN ${cp_sz}B -> 0x7006e500, idle->b.w 0x6e500)"
                            ;;
                        *)
                            log_msg "warning: CP hook fbdownload failed ($cp_dl), continuing with AP fallback"
                            ;;
                    esac
                else
                    log_msg "warning: CP hook check skipped (sz=$cp_sz, idle=$pre_cp)"
                fi
            fi
        else
            lk_send_cmd "mw 0x71047e30 0x00000000" 60000 >/dev/null
            lk_send_cmd "mw 0x71047e3c 0x0adf08ec" 60000 >/dev/null
            lk_send_cmd "mw 0x71047e40 0x00537924" 60000 >/dev/null
            lk_send_cmd "mw 0x71047e48 0x00000000" 60000 >/dev/null
            lk_send_cmd "mw 0x7104b054 0x00000888" 60000 >/dev/null
            lk_send_cmd "mw 0x7104b058 0x000008ec" 60000 >/dev/null
            lk_send_cmd "mw 0x7104b064 0x00000064" 60000 >/dev/null
            lk_send_cmd "mw 0x7104b068 0x000001f4" 60000 >/dev/null
            # N3 0900 L1C2 search-hold (derived from a live L1C2 dump, see re/n3_0900). The analog search
            # state machine (TBB @ 0x73029c00, case 2 @ 0x73029d70) writes #0xbb (close RX window) whenever
            # its (([r4+4]/10) % 48) >> 4 phase changes, giving the ~507 ms dead phase. Turning
            # "beq 0x73029e34" at 0x73029db0 into "b 0x73029e54" always takes the keep-open path.
            # Written only if the exact stock word is present; RAM only, undone by a radio reset.
            # A/B flags (bench only, all off by default; see n3-port-kit AB0..AB4, ABC, ABX): $ODJI_DIR/n3_ab_no_hold skips
            # this search-hold, so the resefsew/AnalG3N patches below can be tested on their own.
            if [ -f "$ODJI_DIR/n3_ab_no_hold" ]; then
                log_msg "N3AB search-hold skipped (n3_ab_no_hold)"
            else
            # Opt-in A/B (touch $ODJI_DIR/n3_onx_mute): OpenN3Display's exact 2-word pair instead, 0x73029db0 ->
            # 0x7320e040 (b 0x73029e34) together with 0x73029d94 -> 0x22022217 (movs r2,#2).
            hold_word="0x7320e050"; hold_desc="b 0x73029e54"
            [ -f "$ODJI_DIR/n3_onx_mute" ] && { hold_word="0x7320e040"; hold_desc="b 0x73029e34, OpenN3Display pair"; }
            pre_hold="$(lk_send_cmd "dw 0x73029db0 1" 200000)"
            if printf '%s' "$pre_hold" | grep -qi "7320d040"; then
                lk_send_cmd "mw 0x73029db0 $hold_word" 60000 >/dev/null
                log_msg "N3 L1C2 search-hold applied (0x73029db0: beq -> $hold_desc)"
            else
                log_msg "N3 L1C2 search-hold skipped: unexpected word at 0x73029db0 ($pre_hold)"
            fi
            fi
            # Opt-in (touch $ODJI_DIR/n3_mutelock): OpenN3Display's second Mute-Lock word. Pins the L1C2 idle scan
            # state at rx_state==2 so the 320/480 ms mute windows never open. Guarded by the stock word (09122217).
            # Credit: nitinbngowda/OpenN3Display (GPL-3.0-or-later). Remove the flag file to go back to stock.
            if [ -f "$ODJI_DIR/n3_mutelock" ] || [ -f "$ODJI_DIR/n3_onx_mute" ]; then
                pre_mute="$(lk_send_cmd "dw 0x73029d94 1" 200000)"
                if printf '%s' "$pre_mute" | grep -qi "09122217"; then
                    lk_send_cmd "mw 0x73029d94 0x22022217" 60000 >/dev/null
                    log_msg "N3 mute-lock applied (0x73029d94 -> 22022217)"
                else
                    log_msg "N3 mute-lock skipped: unexpected word at 0x73029d94 ($pre_mute)"
                fi
            fi
            # A/B: two N3 0900 RAM patches from github.com/resefsew/AnalG3N (GPL-3, loader/assets/payload/n3/
            # s2_rf_switch.sh n3_profile_one + Keep2). Untested by us; each written only if the exact stock word
            # is there, then read back. RAM only, undone by a radio reset like everything else here.
            #   n3_ab_profile1: L1C2 0x73029c64 7ba29906 -> 22019906 (ldrb r2,[r4,#14] -> movs r2,#1: profile 1)
            #   n3_ab_keep2:    L1C  0x710383ec 2104d015 -> 2104d001 (beq +0x2a -> beq +2: skips movs r1,#4; strb)
            n3_ab_patch() { # name addr stock new
                ab_pre="$(lk_send_cmd "dw $2 1" 200000)"
                if printf '%s' "$ab_pre" | grep -qi "$3"; then
                    lk_send_cmd "mw $2 0x$4" 60000 >/dev/null
                    ab_post="$(lk_send_cmd "dw $2 1" 200000)"
                    if printf '%s' "$ab_post" | grep -qi "$4"; then
                        log_msg "N3AB $1 applied ($2: $3 -> $4)"
                    else
                        log_msg "N3AB $1 write NOT verified at $2 ($ab_post)"
                    fi
                else
                    log_msg "N3AB $1 skipped: unexpected word at $2 ($ab_pre)"
                fi
            }
            [ -f "$ODJI_DIR/n3_ab_profile1" ] && n3_ab_patch profile1 0x73029c64 7ba29906 22019906
            [ -f "$ODJI_DIR/n3_ab_keep2" ] && n3_ab_patch keep2 0x710383ec 2104d015 2104d001
            log_msg "N3AB arm: no_hold=$([ -f "$ODJI_DIR/n3_ab_no_hold" ] && echo 1 || echo 0) profile1=$([ -f "$ODJI_DIR/n3_ab_profile1" ] && echo 1 || echo 0) keep2=$([ -f "$ODJI_DIR/n3_ab_keep2" ] && echo 1 || echo 0)"
            # N3 0900 zero-seize stub (opt-in: $ODJI_DIR/n3_zero_seize). 48 bytes at 0x73068000 hook the final IPC send
            # of the L1C2 decode request (bl at 0x73052e1e). The stub always forwards every message, so the stock
            # search state machine keeps running and retunes stay instant, and while the AP hook streams (flag
            # 0x7124fff0 = 1) it zeroes byte [r0+0x17] of message 0xc44b, which stops the stock 6 ms seizes.
            # It also points the stock RXDFE DMA pointers [r0+0x1c..+0x28] at 0x73200000. Design and words from
            # OpenN3Display (nitinbngowda, GPL-3.0-or-later). Applied only on the exact stock words, read back after.
            # Replaces n3_seize_fix (the daemon recognises the stub word and then leaves the seize word alone).
            if [ -f "$ODJI_DIR/n3_zero_seize" ]; then
                zs_site="$(lk_send_cmd "dw 0x73068000 1" 250000)"
                printf '%s' "$zs_site" | grep -qi "00000000" || zs_site="$(lk_send_cmd "dw 0x73068000 1" 250000)"
                zs_hook="$(lk_send_cmd "dw 0x73052e1c 1" 250000)"
                printf '%s' "$zs_hook" | grep -qi "f0084620" || zs_hook="$(lk_send_cmd "dw 0x73052e1c 1" 250000)"
                if printf '%s' "$zs_site" | grep -qi "00000000" && printf '%s' "$zs_hook" | grep -qi "f0084620"; then
                    lk_send_cmd "mw 0x7124fff0 0x00000000" 60000 >/dev/null
                    n3_zs_off=0
                    for w in c024f8df 1000f8dc 8982b159 434bf24c d106429a 75c22200 61c24a04 62426202 \
                             f7f36282 bf00bde9 2004fff0 73200000; do
                        lk_send_cmd "mw $(printf '0x%08x' $((0x73068000 + n3_zs_off))) 0x$w" 60000 >/dev/null
                        n3_zs_off=$((n3_zs_off + 4))
                    done
                    lk_send_cmd "mw 0x73052e1c 0xf0154620" 60000 >/dev/null
                    lk_send_cmd "mw 0x73052e20 0xb015f8ef" 60000 >/dev/null
                    zs_rb="$(lk_send_cmd "dw 0x73052e1c 2" 250000 | tr '\r\n' '  ')"
                    zs_rs="$(lk_send_cmd "dw 0x73068000 12" 250000 | tr '\r\n' '  ')"
                    log_msg "N3ZS stub applied; hook readback: $zs_rb stub readback: $zs_rs"
                else
                    log_msg "N3ZS skipped: unexpected words (site=$zs_site hook=$zs_hook)"
                fi
            fi
            # N3 0900 6 ms seize fix (0x73052e1c f0084620 -> f008e001) is NOT applied here: in place before the
            # first tune it parks the stock search and the tune never locks (status 0xe0000003). s2_sdr_daemon
            # applies it after a locked tune (seize_apply) when $ODJI_DIR/n3_seize_fix exists.
            # Read-only LK diagnostics (dw only), when $ODJI_DIR/n3_diag_lk exists: words OpenN3Display
            # patches on 0900 (CP idle 0x70003bc4/8, CP ITCM tail, 0x73068000 stub site, gain LUT
            # 0x73002e34) and the SHARERAM our ring shares above 0x7330d000. Logged as "N3DIAG".
            if [ -f "$ODJI_DIR/n3_diag_lk" ]; then
                for a in "0x70003bc0 4" "0x7006c000 4" "0x7006e500 4" "0x7006fff0 4" "0x73068000 4" \
                         "0x73002e34 17" "0x73052e1c 2" "0x73029d94 1" "0x7330d000 8" "0x733b0000 4"; do
                    d="$(lk_send_cmd "dw $a" 250000 | tr '\r\n' '  ')"
                    log_msg "N3DIAG dw $a: $d"
                done
            fi
            # Opt-in N3 0900 624 MHz CP 15.36 MSPS DSP offload hook (touch $ODJI_DIR/n3_cp).
            # Ported from OpenN3Display (nitinbngowda, GPL-3.0). Loads s2_cp_hook_n3.bin into volatile
            # CP ITCM (0x7006e500..0x7006ffff) and redirects CP FreeRTOS Idle at 0x70003bc6 (wfi; b.n .-2)
            # to b.w 0x0006e500 (0x70003bc4: bf30ff2b -> f06aff2b, 0x70003bc8: 0000e7fd -> 0000bc9b).
            # Strictly guarded: BOTH original words must read back exact via dw before ANY write is issued.
            if [ -f "$ODJI_DIR/n3_cp" ]; then
                N3_CP_BIN="$VENDOR_ODJI/s2_cp_hook_n3.bin"
                [ -f "$N3_CP_BIN" ] || N3_CP_BIN="$ODJI_DIR/s2_cp_hook_n3.bin"
                [ -f "$N3_CP_BIN" ] || N3_CP_BIN="/data/local/tmp/s2_cp_hook_n3.bin"
                if [ ! -f "$N3_CP_BIN" ]; then
                    log_msg "N3CP skipped: s2_cp_hook_n3.bin not found"
                else
                    cp_sz="$(stat -c %s "$N3_CP_BIN" 2>/dev/null || echo 0)"
                    if [ "$cp_sz" -lt 128 ] || [ "$cp_sz" -gt 6912 ]; then
                        log_msg "N3CP skipped: invalid hook size ($cp_sz B, need 128..6912)"
                    else
                        cp_w1="$(lk_send_cmd "dw 0x70003bc4 1" 250000)"
                        if ! printf '%s' "$cp_w1" | grep -qi "bf30ff2b"; then
                            lk_sync_prompt >/dev/null 2>&1 || true
                            cp_w1="$(lk_send_cmd "dw 0x70003bc4 1" 250000)"
                        fi
                        cp_w2="$(lk_send_cmd "dw 0x70003bc8 1" 250000)"
                        if ! printf '%s' "$cp_w2" | grep -qi "0000e7fd"; then
                            lk_sync_prompt >/dev/null 2>&1 || true
                            cp_w2="$(lk_send_cmd "dw 0x70003bc8 1" 250000)"
                        fi
                        cp_w1_log="$(printf '%s' "$cp_w1" | tr '\r\n' '  ')"
                        cp_w2_log="$(printf '%s' "$cp_w2" | tr '\r\n' '  ')"
                        log_msg "N3CP pre-check: 0x70003bc4=[$cp_w1_log] 0x70003bc8=[$cp_w2_log]"
                        if printf '%s' "$cp_w1" | grep -qi "bf30ff2b" && printf '%s' "$cp_w2" | grep -qi "0000e7fd"; then
                            popup_set "SETUP" "83" "SETTING UP ANALOG RF..." "LOADING N3 624 MHZ CP DSP HOOK"
                            cp_copy_sz=$(( (cp_sz + 31) & ~31 ))
                            cp_copy_hex="$(printf '0x%x' "$cp_copy_sz")"
                            log_msg "N3CP fbdownload $N3_CP_BIN (${cp_sz}B -> $cp_copy_hex)"
                            cp_dl="$(DIE_PROBE_ALLOW_SEND=1 "$DIE_PROBE" "$lk_node" fbdownload "$N3_CP_BIN" 2>&1)"
                            case "$cp_dl" in
                                *OKAY*)
                                    lk_sync_prompt >/dev/null 2>&1 || true
                                    log_msg "N3CP mc 0x61128000 -> 0x7006e500 ($cp_copy_hex)"
                                    lk_send_cmd "mc 0x61128000 0x7006e500 $cp_copy_hex" 250000 >/dev/null
                                    log_msg "N3CP zero control block 0x611ff000 / 0x611ff050 / 0x611ff054"
                                    lk_send_cmd "mw 0x611ff000 0x00000000" 60000 >/dev/null
                                    lk_send_cmd "mw 0x611ff050 0x00000000" 60000 >/dev/null
                                    lk_send_cmd "mw 0x611ff054 0x00000000" 60000 >/dev/null
                                    log_msg "N3CP patch idle 0x70003bc4<-0xf06aff2b 0x70003bc8<-0x0000bc9b"
                                    lk_send_cmd "mw 0x70003bc4 0xf06aff2b" 150000 >/dev/null
                                    lk_send_cmd "mw 0x70003bc8 0x0000bc9b" 150000 >/dev/null
                                    cp_rb="$(lk_send_cmd "dw 0x70003bc4 2" 200000 | tr '\r\n' '  ')"
                                    log_msg "N3CP staged OK (${cp_sz}B -> 0x7006e500); idle readback: $cp_rb"
                                    ;;
                                *)
                                    log_msg "N3CP warning: fbdownload failed ($cp_dl), no CP writes performed, using AP fallback"
                                    ;;
                            esac
                        else
                            log_msg "N3CP skipped: original idle words mismatch (expected bf30ff2b / 0000e7fd), no writes performed"
                        fi
                    fi
                fi
            fi
        fi
        log_msg "L1C Band 4 expanded to 5470.5-5969.5 MHz"
    else
        log_msg "warning: L1C check mismatch at $L1C_CHECK_ADDR ($pre_l1c), continuing"
    fi
    else
        # ODJI_PEEK=1: hook only (read access through iface 10), stock band tables and search, so the
        # DJI digital link keeps working for read-only comparisons. RAM only, undone by a revert.
        log_msg "peek: hook loaded, L1C band expansion and search-hold skipped (digital stays stock)"
    fi

    # Redirect data-partition tbb entries to stock AP boot path 0x6110bcd4
    popup_set "SETUP" "86" "SETTING UP ANALOG RF..." "BOOTING VOLATILE ANALOG RF IMAGE"
    for addr in 0x6110bcca 0x6110bccb 0x6110bccc 0x6110bccd 0x6110bcce 0x6110bcd0 0x6110bcd1; do
        lk_send_cmd "mb $addr 0x06" 60000 >/dev/null
    done

    DIE_PROBE_ALLOW_SEND=1 "$DIE_PROBE" "$lk_node" fbflash modem-sparrow-dsp "$MODEM_SET/dsp.img" >/dev/null 2>&1 || true
    sleep 2
    stop_uart_reader

    node="$(find_usb_devnode 2ca3 1020 32)" || { fail_and_revert "hooked AP 2ca3:1020 timeout"; return 1; }
    log_msg "hooked AP enumerated 2ca3:1020 at $node"

    popup_set "SETUP" "92" "SETTING UP ANALOG RF..." "STARTING 5.8 GHZ RF FRONT-END"
    setprop dji.sdrs_agent_service 1 2>/dev/null || true
    sleep 3

    popup_set "SETUP" "96" "SETTING UP ANALOG RF..." "VERIFYING ANALOG RX LINK"
    tries=0
    while [ "$tries" -lt 10 ]; do
        if [ -x "$USB3_CTL" ] && "$USB3_CTL" ping >/dev/null 2>&1; then
            log_msg "SETUP OK: Sparrow2 volatile Analog RX online!"
            popup_set "DONE" "100" "ANALOG SOURCE READY" "VOLATILE RAM ONLY - REBOOT RESTORES STOCK"
            usleep 900000 2>/dev/null || sleep 1
            popup_clear
            return 0
        fi
        usleep 500000 2>/dev/null || sleep 1
        tries=$((tries + 1))
    done

    fail_and_revert "post-bringup ping failed"
    return 1
}

case "${1:-status}" in
    setup)  cmd_setup ;;
    revert) cmd_revert ;;
    status) cmd_status ;;
    *)
        echo "Usage: $0 {setup|revert|status}" >&2
        exit 2
        ;;
esac
