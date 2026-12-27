#!/system/bin/sh
# s2_rf_switch.sh — 100% On-Device Volatile Analog RF Setup & Stock Revert
#
# Runs completely standalone inside DJI Goggles 3 (e3t_zv902) or Goggles N3 (e3t_zv300)
# with ZERO PC/USB host required and ZERO writes to /vendor or /system.
#
# Usage (on goggles):
#   /system/bin/sh /data/local/tmp/odji/s2_rf_switch.sh setup [Analog|HDZero]
#   /system/bin/sh /data/local/tmp/odji/s2_rf_switch.sh revert [Analog|HDZero]
#   /system/bin/sh /data/local/tmp/odji/s2_rf_switch.sh status
#
# Writes live popup progress to $ODJI_T/rfpu (STATE|PCT|LINE1|LINE2|TITLE)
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
RECEIVER="${2:-Analog}"   # both run on the same radio images; HDZero tunes a little lower
UART_LOG="$ODJI_T/lk-uart.log"
LOCK_DIR="$ODJI_T/rf-switch.lock"
LOG_FILE="$ODJI_DIR/rf-switch.log"

LOCK_HELD=0
# Starting a program takes the goggles 25 ms, and printf, tr and mv are programs there: this script sends some 60
# commands and logs 25 lines, so it does both with what the shell has built in.
CR=$'\r'
NL="
"

mkdir -p "$ODJI_DIR" 2>/dev/null || true

# With the milliseconds since the script began. The shell counts in 32 bits: seconds and microseconds apart.
T0="${EPOCHREALTIME:-0.000000}"
log_msg() {
    now="${EPOCHREALTIME:-0.000000}"
    ms=$(( (${now%.*} - ${T0%.*}) * 1000 + (1${now#*.} - 1${T0#*.}) / 1000 ))
    msg="[rf-switch] $ms ms: ${1//[$CR$NL]/ }"
    echo "$msg" >> "$LOG_FILE" 2>/dev/null || true
    echo "$msg"
}

has() { case "$1" in *"$2"*) return 0 ;; esac; return 1; }

popup_set() {
    # $1=STATE (SETUP|REVERT|DONE|ERROR) $2=PCT $3=LINE1 $4=LINE2
    # In place: the reader never finds an empty file, and stops at the end of the line
    echo "$1|$2|$3|$4|$RECEIVER FPV" 1<> "$POPUP_FILE" 2>/dev/null || true
}

popup_clear() {
    rm -f "$POPUP_FILE" 2>/dev/null || true
}

cleanup_all() {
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
    tries="$3" # each try = 50 ms
    i=0
    while [ "$i" -lt "$tries" ]; do
        for d in /sys/bus/usb/devices/*; do
            [ -f "$d/idVendor" ] || continue
            { read -r v < "$d/idVendor" && read -r p < "$d/idProduct"; } 2>/dev/null || continue
            if [ "$v" = "$want_v" ] && [ "$p" = "$want_p" ]; then
                { read -r b < "$d/busnum" && read -r a < "$d/devnum"; } 2>/dev/null || continue
                printf '/dev/bus/usb/%03d/%03d\n' "$b" "$a"
                return 0
            fi
        done
        usleep 50000 2>/dev/null || sleep 1
        i=$((i + 1))
    done
    return 1
}

# DJI's radio service; off = until init says that it has stopped, at most 3 s.
agent_stop() {
    setprop dji.sdrs_agent_service 0 2>/dev/null || true
    i=0
    while [ "$i" -lt 60 ] && [ "$(getprop init.svc.dji_sdrs_agent 2>/dev/null)" != "stopped" ]; do
        usleep 50000 2>/dev/null || sleep 1
        i=$((i + 1))
    done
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

# The loader's console on fd 3
lk_start_uart() {
    : > "$UART_LOG"
    stty -F /dev/ttyS1 921600 raw -echo -iuclc 2>/dev/null || true
    exec 3<>/dev/ttyS1
}

# Sends a command and prints the answer. The loader echoes the command and ends its answer with "] " on a new line:
# reading up to there takes 1 to 2 ms, and what an earlier command left behind has no such echo. At most 1 s of silence.
lk_send_cmd() {
    lk_out=""
    part=""
    echo -n "$1$CR" >&3 || return 1
    while IFS= read -r -t "${2:-1}" -d ']' part <&3; do
        lk_out="$lk_out$part]"
        part=""
        case "$lk_out" in *"$1"*"$NL]") break ;; esac
    done
    lk_out="$lk_out$part"
    echo "$lk_out" >> "$UART_LOG" 2>/dev/null || true
    echo -n "$lk_out"
}

lk_sync_prompt() {
    tries=0
    while [ "$tries" -lt 8 ]; do
        has "$(lk_send_cmd "" 0.3)" "]" && return 0
        tries=$((tries + 1))
    done
    return 1
}

# Back to DJI's radio program: its service loads it after the reset.
do_hw_revert() {
    rm -f "$ODJI_T/canvas" "$ODJI_T/canvas.tmp" 2>/dev/null || true
    agent_stop
    n=0
    pulse_gpio0_reset || n=40
    # The kernel notices the reset a little later; until then the old device is still listed.
    while [ "$n" -lt 40 ] && find_usb_devnode 2ca3 1020 1 >/dev/null; do usleep 50000 2>/dev/null || sleep 1; n=$((n + 1)); done
    setprop dji.sdrs_agent_service 1 2>/dev/null || true
    if [ "$n" -eq 40 ]; then
        log_msg "warning: the radio did not reset"
        return 1
    fi
    log_msg "radio reset"
    if node="$(find_usb_devnode 2ca3 1020 280)"; then
        log_msg "stock 2ca3:1020 is back at $node"
        return 0
    fi
    log_msg "warning: stock 2ca3:1020 not seen within 14 s"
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
    popup_set "REVERT" "50" "Returning to DJI" "Starting the DJI O4 link"
    if do_hw_revert; then
        popup_clear
        return 0
    fi
    popup_set "ERROR" "0" "DJI video did not start" "Restart the goggles to restore DJI video"
    sleep 2
    popup_clear
    return 1
}

fail_and_revert() {
    reason="$1"
    log_msg "SETUP ERROR: $reason -> auto-reverting to stock"
    popup_set "ERROR" "0" "$RECEIVER could not start" "Returning to DJI video"
    do_hw_revert || true
    sleep 2
    popup_clear
    return 1
}

cmd_setup() {
    acquire_lock || return 1
    log_msg "=== SETUP volatile Analog RF image ==="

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

    popup_set "SETUP" "8" "Starting $RECEIVER" "Switching from DJI video"
    agent_stop

    popup_set "SETUP" "16" "Starting $RECEIVER" "Resetting the receiver"
    pulse_gpio0_reset || { fail_and_revert "gpio0 reset failed"; return 1; }
    br_node="$(find_usb_devnode 2ca3 0040 160)" || { fail_and_revert "BootROM 2ca3:0040 timeout"; return 1; }
    log_msg "BootROM at $br_node"

    popup_set "SETUP" "24" "Starting $RECEIVER" "Preparing the receiver"
    out="$(DIE_PROBE_ALLOW_SEND=1 "$DIE_PROBE" "$br_node" brload /vendor/modem_firmware/sparrow2/bootarea.img 2>&1)"
    case "$out" in
        *"brload OK"*) ;;
        *) fail_and_revert "brload failed: $out"; return 1 ;;
    esac

    lk_node="$(find_usb_devnode 18d1 d00d 160)" || { fail_and_revert "LK 18d1:d00d timeout"; return 1; }
    log_msg "LK fastboot at $lk_node"

    popup_set "SETUP" "32" "Starting $RECEIVER" "Connecting to the receiver"
    lk_start_uart
    lk_sync_prompt || { fail_and_revert "LK UART prompt sync failed"; return 1; }
    lk_send_cmd "mb 0x6110bcc9 0x57" >/dev/null

    # Stage all 12 stock images into volatile Sparrow2 RAM.
    # DJI hardlinks /vendor/modem_firmware/sparrow2/*.img to whichever aircraft the user
    # last selected (O4 Lite, O4 Pro, Avata 2, O3, Neo, etc.), each with different ap/cp/l1c
    # layouts; the linked wa020 fails the OMC slot check at 0x88c. Always stage our verified
    # za530_lite set for volatile Analog RX when present, including its calibration files so
    # the CP hook matches the CP firmware (mixing /cali from another set loops USB reads);
    # reverting to digital still boots the user's active aircraft untouched.
    MODEM_DIR="/vendor/modem_firmware/sparrow2"
    MODEM_SET="$MODEM_DIR"
    if [ -f "$MODEM_DIR/za530_lite/ap.img" ] && \
       [ -f "$MODEM_DIR/za530_lite/l1c.img" ] && \
       [ -f "$MODEM_DIR/za530_lite/cp.img" ]; then
        MODEM_SET="$MODEM_DIR/za530_lite"
    fi
    log_msg "modem_set=$MODEM_SET"
    stage_idx=0
    for spec in \
        "modem-pub_key:$MODEM_DIR/bootarea.img" \
        "modem-sparrow-scp:$MODEM_SET/scp.img" \
        "modem-sparrow-info:$MODEM_SET/share_info.bin" \
        "modem-sparrow-amt:/cali/sdr/nvram/amt.bin" \
        "modem-sparrow-pwr:$MODEM_SET/pwr.bin" \
        "modem-sparrow-cpnvram:$MODEM_SET/cp_nvram.bin" \
        "modem-sparrow-rfnvram:$MODEM_SET/rf_nvram.bin" \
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
        popup_set "SETUP" "$pct" "Starting $RECEIVER" "Loading the receiver ($stage_idx/12)"
        out="$(DIE_PROBE_ALLOW_SEND=1 "$DIE_PROBE" "$lk_node" fbflash "$part" "$img" 2>&1)"
        case "$out" in
            *OKAY*) ;;
            *) fail_and_revert "fbflash $part failed: $out"; return 1 ;;
        esac
    done
    log_msg "all 12 stock images staged"

    lk_sync_prompt || { fail_and_revert "LK prompt lost after staging"; return 1; }

    popup_set "SETUP" "74" "Starting $RECEIVER" "Checking the receiver"
    pre="$(lk_send_cmd "dw $OMC_CHECK_ADDR 8")"
    if ! has "$pre" "$EXPECTED_OMC"; then
        fail_and_revert "OMC slot check failed at $OMC_CHECK_ADDR (expected $EXPECTED_OMC): $pre"
        return 1
    fi

    out="$(DIE_PROBE_ALLOW_SEND=1 "$DIE_PROBE" "$lk_node" fbdownload "$HOOK_BIN" 2>&1)"
    case "$out" in
        *OKAY*) ;;
        *) fail_and_revert "fbdownload hook failed: $out"; return 1 ;;
    esac
    lk_sync_prompt || { fail_and_revert "LK prompt lost after fbdownload"; return 1; }

    lk_send_cmd "mc 0x61128000 0x51000 $copy_hex" >/dev/null
    lk_send_cmd "mw $OMC_SLOT 0x00051001" >/dev/null

    if [ "${ODJI_PEEK:-0}" != "1" ]; then
    # Expand L1C calibrated Band 4 in volatile RAM to 5470.5-5969.5 MHz (RX only)
    popup_set "SETUP" "80" "Starting $RECEIVER" "Preparing the 5.8 GHz channels"
    pre_l1c="$(lk_send_cmd "dw $L1C_CHECK_ADDR 4")"
    if has "$pre_l1c" "0a8009eb"; then
        if [ "$prod" = "e3t_zv902" ]; then
            lk_send_cmd "mw 0x71047078 0x00000000" >/dev/null
            lk_send_cmd "mw 0x71047084 0x0adf08ec" >/dev/null
            lk_send_cmd "mw 0x71047088 0x00537924" >/dev/null
            lk_send_cmd "mw 0x71047090 0x00000000" >/dev/null
            lk_send_cmd "mw 0x710493f4 0x00000888" >/dev/null
            lk_send_cmd "mw 0x710493f8 0x000008ec" >/dev/null
            lk_send_cmd "mw 0x71049408 0x01f40000" >/dev/null
            lk_send_cmd "mw 0x7104940c 0x02270000" >/dev/null
            # Lock G3 L1C2 idle scan state permanently in rx_state==2 (100% continuous 5.8 GHz RX,
            # eliminates 320ms/480ms mute window -> enables 50/60 FPS low-latency analog video!)
            pre_l1c2="$(lk_send_cmd "dw 0x7302a860 1")"
            if has "$pre_l1c2" "faf1fbb2"; then
                lk_send_cmd "mw 0x7302a710 0x0a02f04f" >/dev/null
                lk_send_cmd "mw 0x7302a798 0xf04f1012" >/dev/null
                lk_send_cmd "mw 0x7302a79c 0x98260a02" >/dev/null
                lk_send_cmd "mw 0x7302a860 0x0a02f04f" >/dev/null
                lk_send_cmd "mw 0x7302a890 0xd10fa00e" >/dev/null
                log_msg "L1C2 continuous 5.8 GHz RX lock applied (rx_state=2 100%)"
            fi
            # Suppress L1C2 -> Eagle DSP O4 preamble-search IPC (0x730572e4: bl 0x73062822 -> nop; nop).
            # Prevents Eagle DSP false-triggering on strong analog VTX / 5 GHz WiFi signals and
            # seizing the RX front-end for 6 ms (PBCH / 2x CCH0 + 1x SCH0), while keeping L1C
            # 1 ms tick, RXDFE, and all cold DMA arms 100% intact.
            pre_dspipc="$(lk_send_cmd "dw 0x730572e4 1")"
            if has "$pre_dspipc" "fa9df00b"; then
                lk_send_cmd "mw 0x730572e4 0xbf00bf00" >/dev/null
                log_msg "L1C2 Eagle DSP preamble-search IPC suppressed (zero 6ms RX seizes)"
            fi
            # Load volatile Sparrow2 CP (624 MHz Cortex-M7 r1p2) 15.36 MSPS DSP offload hook into
            # zero-wait-state CP ITCM (0x7006e500..0x7006ffff, 6,912 B free past cp.bin end @ 0x6e490)!
            CP_BIN="$VENDOR_ODJI/s2_cp_hook_g3.bin"
            [ -f "$CP_BIN" ] || CP_BIN="$ODJI_DIR/s2_cp_hook_g3.bin"
            [ -f "$CP_BIN" ] || CP_BIN="/data/local/tmp/s2_cp_hook_g3.bin"
            if [ -f "$CP_BIN" ]; then
                cp_sz="$(stat -c %s "$CP_BIN" 2>/dev/null || echo 0)"
                pre_cp="$(lk_send_cmd "dw 0x70004118 4")"
                if [ "$cp_sz" -ge 128 ] && [ "$cp_sz" -le 6912 ] && has "$pre_cp" "e7fdbf30"; then
                    popup_set "SETUP" "83" "Starting $RECEIVER" "Loading the signal processor"
                    cp_copy_sz=$(( (cp_sz + 31) & ~31 ))
                    cp_copy_hex="$(printf '0x%x' "$cp_copy_sz")"
                    cp_dl="$(DIE_PROBE_ALLOW_SEND=1 "$DIE_PROBE" "$lk_node" fbdownload "$CP_BIN" 2>&1)"
                    case "$cp_dl" in
                        *OKAY*)
                            lk_sync_prompt >/dev/null 2>&1 || true
                            lk_send_cmd "mc 0x61128000 0x7006e500 $cp_copy_hex" >/dev/null
                            lk_send_cmd "mw 0x611ff000 0x00000000" >/dev/null
                            lk_send_cmd "mw 0x611ff050 0x00000000" >/dev/null
                            lk_send_cmd "mw 0x611ff054 0x00000000" >/dev/null
                            lk_send_cmd "mw 0x70004118 0xb9f2f06a" >/dev/null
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
            lk_send_cmd "mw 0x71047e30 0x00000000" >/dev/null
            lk_send_cmd "mw 0x71047e3c 0x0adf08ec" >/dev/null
            # The first channel's frequency in kHz. The radio tunes 0.5 MHz above a channel, and its own offset spoils
            # what it finds there: a carrier of HDZero's picture. 0.566 MHz lower are only empty ones (docs/safety.md).
            base=00537924
            [ "$RECEIVER" != HDZero ] || base=005376ee
            lk_send_cmd "mw 0x71047e40 0x$base" >/dev/null
            lk_send_cmd "mw 0x71047e48 0x00000000" >/dev/null
            lk_send_cmd "mw 0x7104b054 0x00000888" >/dev/null
            lk_send_cmd "mw 0x7104b058 0x000008ec" >/dev/null
            lk_send_cmd "mw 0x7104b064 0x00000064" >/dev/null
            lk_send_cmd "mw 0x7104b068 0x000001f4" >/dev/null
            # Written only if the exact stock word is there, then read back. RAM only, undone by a radio reset like
            # everything else here.
            n3_ab_patch() { # name addr stock new
                ab_pre="$(lk_send_cmd "dw $2 1")"
                if has "$ab_pre" "$3"; then
                    lk_send_cmd "mw $2 0x$4" >/dev/null
                    ab_post="$(lk_send_cmd "dw $2 1")"
                    if has "$ab_post" "$4"; then
                        log_msg "N3AB $1 applied ($2: $3 -> $4)"
                    else
                        log_msg "N3AB $1 write NOT verified at $2 ($ab_post)"
                    fi
                else
                    log_msg "N3AB $1 skipped: unexpected word at $2 ($ab_pre)"
                fi
            }
            # The analog search (state 2 at 0x73029d70) steps through two scan slots and three gains on a timer and closes
            # its receive window at every step: some 0.5 s without samples. Fix both, and the window stays open: the first
            # slot, and the second gain, because the first leaves the front amplifier off (8 to 11 dB less signal to noise,
            # docs/safety.md). The search still tunes at once when asked: tune_5g_sync in s2_ap_hook.c for the channel,
            # n3_scan_slot in s2_sdr_daemon.c for the slot.
            n3_ab_patch search_slot 0x73029da4 f0f1fbb0 bf002000   # udiv r0,r0,r1 -> movs r0,#0
            n3_ab_patch search_gain 0x73029d94 09122217 22012217   # lsrs r2,r2,#4 -> movs r2,#1
            # Bench only, from github.com/resefsew/AnalG3N (GPL-3): beq +0x2a -> beq +2, skips movs r1,#4; strb.
            [ -f "$ODJI_DIR/n3_ab_keep2" ] && n3_ab_patch keep2 0x710383ec 2104d015 2104d001
            # N3 0900 zero-seize stub (opt-in: $ODJI_DIR/n3_zero_seize). 48 bytes at 0x73068000 hook the final IPC send
            # of the L1C2 decode request (bl at 0x73052e1e). The stub always forwards every message, so the stock
            # search state machine keeps running and retunes stay instant, and while the AP hook streams (flag
            # 0x7124fff0 = 1) it zeroes byte [r0+0x17] of message 0xc44b, which stops the stock 6 ms seizes.
            # It also points the stock RXDFE DMA pointers [r0+0x1c..+0x28] at 0x73200000. Design and words from
            # OpenN3Display (nitinbngowda, GPL-3.0-or-later). Applied only on the exact stock words, read back after.
            # Replaces n3_seize_fix (the daemon recognises the stub word and then leaves the seize word alone).
            if [ -f "$ODJI_DIR/n3_zero_seize" ]; then
                zs_site="$(lk_send_cmd "dw 0x73068000 1")"
                has "$zs_site" "00000000" || zs_site="$(lk_send_cmd "dw 0x73068000 1")"
                zs_hook="$(lk_send_cmd "dw 0x73052e1c 1")"
                has "$zs_hook" "f0084620" || zs_hook="$(lk_send_cmd "dw 0x73052e1c 1")"
                if has "$zs_site" "00000000" && has "$zs_hook" "f0084620"; then
                    lk_send_cmd "mw 0x7124fff0 0x00000000" >/dev/null
                    for w in 00:c024f8df 04:1000f8dc 08:8982b159 0c:434bf24c 10:d106429a 14:75c22200 18:61c24a04 \
                             1c:62426202 20:f7f36282 24:bf00bde9 28:2004fff0 2c:73200000; do
                        lk_send_cmd "mw 0x730680${w%:*} 0x${w#*:}" >/dev/null
                    done
                    lk_send_cmd "mw 0x73052e1c 0xf0154620" >/dev/null
                    lk_send_cmd "mw 0x73052e20 0xb015f8ef" >/dev/null
                    zs_rb="$(lk_send_cmd "dw 0x73052e1c 2")"
                    zs_rs="$(lk_send_cmd "dw 0x73068000 12")"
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
                    d="$(lk_send_cmd "dw $a")"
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
                        cp_w1="$(lk_send_cmd "dw 0x70003bc4 1")"
                        if ! has "$cp_w1" "bf30ff2b"; then
                            lk_sync_prompt >/dev/null 2>&1 || true
                            cp_w1="$(lk_send_cmd "dw 0x70003bc4 1")"
                        fi
                        cp_w2="$(lk_send_cmd "dw 0x70003bc8 1")"
                        if ! has "$cp_w2" "0000e7fd"; then
                            lk_sync_prompt >/dev/null 2>&1 || true
                            cp_w2="$(lk_send_cmd "dw 0x70003bc8 1")"
                        fi
                        log_msg "N3CP pre-check: 0x70003bc4=[$cp_w1] 0x70003bc8=[$cp_w2]"
                        if has "$cp_w1" "bf30ff2b" && has "$cp_w2" "0000e7fd"; then
                            popup_set "SETUP" "83" "Starting $RECEIVER" "Loading the signal processor"
                            cp_copy_sz=$(( (cp_sz + 31) & ~31 ))
                            cp_copy_hex="$(printf '0x%x' "$cp_copy_sz")"
                            log_msg "N3CP fbdownload $N3_CP_BIN (${cp_sz}B -> $cp_copy_hex)"
                            cp_dl="$(DIE_PROBE_ALLOW_SEND=1 "$DIE_PROBE" "$lk_node" fbdownload "$N3_CP_BIN" 2>&1)"
                            case "$cp_dl" in
                                *OKAY*)
                                    lk_sync_prompt >/dev/null 2>&1 || true
                                    log_msg "N3CP mc 0x61128000 -> 0x7006e500 ($cp_copy_hex)"
                                    lk_send_cmd "mc 0x61128000 0x7006e500 $cp_copy_hex" >/dev/null
                                    log_msg "N3CP zero control block 0x611ff000 / 0x611ff050 / 0x611ff054"
                                    lk_send_cmd "mw 0x611ff000 0x00000000" >/dev/null
                                    lk_send_cmd "mw 0x611ff050 0x00000000" >/dev/null
                                    lk_send_cmd "mw 0x611ff054 0x00000000" >/dev/null
                                    log_msg "N3CP patch idle 0x70003bc4<-0xf06aff2b 0x70003bc8<-0x0000bc9b"
                                    lk_send_cmd "mw 0x70003bc4 0xf06aff2b" >/dev/null
                                    lk_send_cmd "mw 0x70003bc8 0x0000bc9b" >/dev/null
                                    cp_rb="$(lk_send_cmd "dw 0x70003bc4 2")"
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
        log_msg "L1C Band 4 expanded to 5470.5-5969.5 MHz${base:+, first channel at 0x$base kHz}"
    else
        log_msg "warning: L1C check mismatch at $L1C_CHECK_ADDR ($pre_l1c), continuing"
    fi
    else
        # ODJI_PEEK=1: hook only (read access through iface 10), stock band tables and search, so the
        # DJI digital link keeps working for read-only comparisons. RAM only, undone by a revert.
        log_msg "peek: hook loaded, L1C band expansion and search patches skipped (digital stays stock)"
    fi

    # Redirect data-partition tbb entries to stock AP boot path 0x6110bcd4
    popup_set "SETUP" "86" "Starting $RECEIVER" "Starting the receiver"
    for addr in 0x6110bcca 0x6110bccb 0x6110bccc 0x6110bccd 0x6110bcce 0x6110bcd0 0x6110bcd1; do
        lk_send_cmd "mb $addr 0x06" >/dev/null
    done

    DIE_PROBE_ALLOW_SEND=1 "$DIE_PROBE" "$lk_node" fbflash modem-sparrow-dsp "$MODEM_SET/dsp.img" >/dev/null 2>&1 || true

    node="$(find_usb_devnode 2ca3 1020 200)" || { fail_and_revert "hooked AP 2ca3:1020 timeout"; return 1; }
    log_msg "hooked AP enumerated 2ca3:1020 at $node"

    popup_set "SETUP" "92" "Starting $RECEIVER" "Opening the 5.8 GHz band"
    setprop dji.sdrs_agent_service 1 2>/dev/null || true

    tries=0
    while [ "$tries" -lt 80 ]; do
        if [ -x "$USB3_CTL" ] && "$USB3_CTL" ping >/dev/null 2>&1; then
            log_msg "SETUP OK: Sparrow2 volatile Analog RX online!"
            popup_clear
            return 0
        fi
        usleep 100000 2>/dev/null || sleep 1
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
