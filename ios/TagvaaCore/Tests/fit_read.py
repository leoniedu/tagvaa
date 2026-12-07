"""Reads a FIT activity with CRC checks on and prints what FitTests.swift checks, as JSON.

Usage: .venv/bin/python -I ios/TagvaaCore/Tests/fit_read.py activity.fit
"""
import datetime
import json
import sys

import fitdecode


def plain(value):
    return value.isoformat() if isinstance(value, datetime.datetime) else value


out = {"file_id": {}, "records": [], "events": [], "laps": 0, "session": {}, "activity": {}}
with fitdecode.FitReader(sys.argv[1], check_crc=fitdecode.CrcCheck.RAISE,
                         error_handling=fitdecode.ErrorHandling.RAISE) as fr:
    for frame in fr:
        if frame.frame_type != fitdecode.FIT_FRAME_DATA:
            continue
        v = {f.name: plain(f.value) for f in frame.fields}
        if frame.name == "file_id":
            out["file_id"] = {k: v.get(k) for k in ("type", "manufacturer", "product", "time_created")}
        elif frame.name == "record":
            out["records"].append({
                "timestamp": v.get("timestamp"),
                "position_lat": v.get("position_lat"),
                "position_long": v.get("position_long"),
                "distance": v.get("distance"),
                "speed": v.get("speed", v.get("enhanced_speed")),
                "cadence": v.get("cadence"),
            })
        elif frame.name == "event":
            out["events"].append({"event": v.get("event"), "event_type": v.get("event_type")})
        elif frame.name == "lap":
            out["laps"] += 1
        elif frame.name == "session":
            out["session"] = {k: v.get(k) for k in ("sport", "total_distance", "total_elapsed_time", "num_laps")}
        elif frame.name == "activity":
            out["activity"] = {"num_sessions": v.get("num_sessions")}
print(json.dumps(out))
