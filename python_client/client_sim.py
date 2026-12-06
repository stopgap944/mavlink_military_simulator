import sys, threading, time
from pymavlink import mavutil
from pymavlink.dialects.v10.all import *
import mavlink_military

mavutil.mavlink = mavlink_military
teensy = "serial:///dev/tty.usbmodem21213401:115200"
send_lock = threading.Lock()

def send_heartbeat(source):
    period = 1 # 1 Hz
    next_time = time.monotonic() + period

    while True:
        with send_lock:
            source.mav.heartbeat_send(MAV_TYPE_QUADROTOR,
                MAV_AUTOPILOT_GENERIC, MAV_MODE_FLAG_STABILIZE_ENABLED | MAV_MODE_FLAG_SAFETY_ARMED | MAV_MODE_FLAG_CUSTOM_MODE_ENABLED,
                2, MAV_STATE_ACTIVE )

        current_time = time.monotonic()
        wait_time = next_time - current_time

        if wait_time > 0:
            time.sleep(wait_time)

        next_time += period

try:
    pld_manager = mavutil.mavlink_connection(teensy, baud=115200,
        source_system=1,
        source_component=mavutil.mavlink.MAV_COMP_ID_AUTOPILOT1)

    t = threading.Thread(target=send_heartbeat, args=(pld_manager,))
    t.start()

    result = pld_manager.wait_heartbeat(timeout=10)

    if result is not None:

        while True:
            pass

    else:
        raise RuntimeError("heartbeat not found")

except RuntimeError as e:
    print(e)

finally:
    t.join()
