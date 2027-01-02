#!/system/bin/sh
# odji_boot.sh - N3 boot launcher (flat /vendor file). Started once per boot by /vendor/b.so inside dji_sys
# (u:r:dji_services:s0). Always boots to stock DJI digital, starts the analog decoder idle, then relaunches
# dji_glasses with the /vendor mods. If the modded UI dies and nothing replaced it, stock UI is restored.
# Kill switch: touch /data/local/tmp/odji/DISABLED (b.so then does nothing). Undo: restore stock gps.default.so.
S=/data/local/tmp/odji
LOG=$S/boot.log
log() { echo "[boot $(date +%T)] $1" >> $LOG 2>/dev/null; }
mkdir -p $S 2>/dev/null
log "start ctx=$(cat /proc/self/attr/current 2>/dev/null)"
[ "$(cat /sys/devices/platform/soc/soc:bootmode/bootmode 2>/dev/null)" = "1" ] && { log "charger mode, skip"; exit 0; }
# A second manual start must not clear a live session's journal or its radio recovery marker.
if pidof s2_sdr_daemon >/dev/null || pidof tw-avatar >/dev/null; then
    log "receiver already running, skip"
    exit 0
fi
[ -f $S/DISABLED ] && { log "DISABLED, stay stock"; exit 0; }

# Manual starts need the same boot identity as n3_boot.c, including installs without a boot hook.
rm -f "$S/analog.status"
cat /proc/sys/kernel/random/boot_id > "$S/.boot_id" || rm -f "$S/.boot_id"

# Always start in DJI digital: no replayed analog command, mode 0, no stale overlay or popup state.
# /data survives reboot, so a leftover analog popup/canvas/lock from the last session would otherwise make
# the video mod redraw a frozen "setting up analog" popup and the input guard swallow every button on boot.
: > $S/analog.cmd
[ -f $S/analog.conf ] && sed -i 's/^mode=.*/mode=0/' $S/analog.conf
rm -f $S/analog-on $S/overlay-on $S/music-on 2>/dev/null
# N3 shared runtime lives in /data/local/tmp/o (the N3 rewrite of the G3 /tmp paths): popup, canvas, shm, lock.
rm -f /data/local/tmp/o/analog-on /data/local/tmp/o/overlay-on /data/local/tmp/o/rfpu \
      /data/local/tmp/o/canvas /data/local/tmp/o/canvas.tmp /data/local/tmp/o/shm 2>/dev/null
rm -rf /data/local/tmp/o/rf-switch.lock 2>/dev/null

# Wait for the stock UI so DJI finishes its own start-up first.
n=0
while [ $n -lt 60 ] && ! pidof dji_glasses >/dev/null; do sleep 1; n=$((n + 1)); done
pidof dji_glasses >/dev/null || { log "no stock dji_glasses after 60s, abort"; exit 0; }
sleep 3
[ -f $S/DISABLED ] && { log "DISABLED, stay stock"; exit 0; }

if ! pidof s2_sdr_daemon >/dev/null; then
    # keep the last session's log (a flight's perf / conceal / slip history) across the reboot
    [ -s $S/sdr-daemon.log ] && mv -f $S/sdr-daemon.log $S/sdr-daemon.log.prev
    /vendor/s2_sdr_daemon --daemon > $S/sdr-daemon.log 2>&1 < /dev/null &
    log "decoder started"
fi

export ANDROID_ROOT=/system ANDROID_DATA=/data ANDROID_STORAGE=/storage ANDROID_ASSETS=/system/app
export EXTERNAL_STORAGE=/sdcard ASEC_MOUNTPOINT=/mnt/asec DOWNLOAD_CACHE=/data/cache ANDROID_BOOTLOGO=1
setprop dji.glasses_service 0
for i in 1 2 3 4 5 6 7 8 9 10; do pidof dji_glasses >/dev/null || break; pkill -x dji_glasses; sleep 0.5; done
for i in 1 2 3 4; do pidof dji_glasses >/dev/null || break; pkill -9 -x dji_glasses; sleep 0.5; done
P=""
for m in $(cat $S/ui_preload 2>/dev/null | tr ':' ' '); do P="$P/vendor/$m:"; done
LD_PRELOAD="${P}/vendor/libodji_loader.so" ODJI_MODS_DIR=/vendor ODJI_STATE_DIR=$S \
    /system/bin/dji_glasses -g -f > $S/ui.log 2>&1 < /dev/null &
UI=$!
log "modded UI pid=$UI"

# Screen Cast captures the N3 display through app_liveview; N3 boots with stream_source_type=0.
# Turn it on after the modded UI has started: restarting dji_glasses reinitializes the media
# pipeline, and a setting made before that restart left liveview sessions without frames.
sleep 2
if [ -x /vendor/tw-screensrc ]; then /vendor/tw-screensrc 1 >> $LOG 2>&1; fi

# Screen Cast bridge listens on loopback for the PC's ADB forward. On by default; the
# TWGlass Mods toggle writes $S/screencast.off when switched off.
CAST=$S/screencast
if [ -x /vendor/tw-screencast ] && [ ! -f $S/screencast.off ]; then
    mkdir -p $CAST/run 2>/dev/null
    printf 'port=47800\ndiscovery=0\n' > $CAST/sc.conf 2>/dev/null
    TG_RUN_DIR=$CAST/run TG_CONFIG_FILE=$CAST/sc.conf setsid /vendor/tw-screencast --listen=127.0.0.1:47800 >> $CAST/out.txt 2>&1 < /dev/null &
    log "screencast bridge started"
    if [ -x /vendor/tw-hi60 ]; then
        setsid /vendor/tw-hi60 --listen=127.0.0.1:47802 >> $CAST/out.txt 2>&1 < /dev/null &
        log "hi60 server started"
    fi
fi

# Keep root ADB on USB so a PC (Ark Race Monitor) can forward Screen Cast without host setup.
# Same gadget switch as `tg adb --persist`, after setup_usb.sh and the UI have settled.
(
    sleep 6
    case "$(getprop sys.usb.config)" in
        *adb*) ;;
        *)
            setprop service.adb.root 1
            setprop sys.usb.config none
            sleep 1
            setprop sys.usb.config rndis,mass_storage,bulk,acm,adb
            log "adb $(getprop sys.usb.config)"
            ;;
    esac
) </dev/null >/dev/null 2>&1 &

wait $UI
log "modded UI exited rc=$?"
sleep 3
if ! pidof dji_glasses >/dev/null; then
    log "no UI running, restoring stock"
    setprop dji.glasses_service 1
fi
exit 0
