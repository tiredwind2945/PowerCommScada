"""Shared mixed workload evidence checks for the runner and offline reports."""
import re


def calculated_alarm_health(data):
    """Include the pre-stop samples even when a clean restart resets counts."""
    required = ("online mixed steady load", "waiting for fresh recovery baseline", "live recovery")
    snapshots = []
    for phase in required:
        samples = [w.get("health") for w in data.get("windows", []) if w.get("phase") == phase]
        snapshots.extend(samples or ([None] if data.get("complete") else []))
    for health in ((data.get("beforeOutage") or {}).get("health"), data.get("finalHealth")):
        if health or data.get("complete"):
            snapshots.append(health)
    if data.get("failureHealth"):
        snapshots.append(data["failureHealth"])
    rejected, failed = [], []
    healthy = bool(snapshots)
    for snapshot in snapshots:
        checks = [c for c in (snapshot or {}).get("checks", []) if c.get("name") == "calculated-alarms"]
        if len(checks) != 1:
            continue
        healthy = healthy and checks[0].get("status") == "ok"
        detail = checks[0].get("detail", "")
        if not isinstance(detail, str):
            continue
        counts = re.findall(r"(?:^|; )(rejected|failed)=(\d+)(?=;|$)", detail)
        if len(counts) != 2 or len(dict(counts)) != 2:
            continue
        rejected.append(int(dict(counts)["rejected"]))
        failed.append(int(dict(counts)["failed"]))
    return {"samples": len(rejected), "missing": len(snapshots) - len(rejected),
            "healthy": healthy and len(snapshots) == len(rejected) and not any(rejected) and not any(failed),
            "maxRejected": max(rejected, default=None), "maxFailed": max(failed, default=None)}
