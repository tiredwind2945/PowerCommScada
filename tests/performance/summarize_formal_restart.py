#!/usr/bin/env python3
"""Summarize the initial setup and each independent restart in a formal replay."""
import argparse
import json
from pathlib import Path


def load_lines(path):
    with path.open() as reader:
        return [json.loads(line) for line in reader]


def first(events, name, **fields):
    return next((r for r in events if r['event'] == name
                 and all(r.get(k) == v for k, v in fields.items())), None)


def seconds(begin, end):
    if begin is not None and end is not None:
        return round((end['monoUs'] - begin['monoUs']) / 1_000_000, 6)


def summarize_round(rows, spawn, points):
    checkpoints = {
        'processStarted': first(rows, 'forward_restart_spawned'),
        'probeInstalled': first(rows, 'forward_probe_started'),
        'inputFirst': first(rows, 'input_observed', unique=1),
        'inputHalf': first(rows, 'input_observed', unique=points // 2),
        'inputComplete': first(rows, 'input_observed', unique=points),
        'outputFirst': first(rows, 'output_modeled', unique=1),
        'outputHalf': first(rows, 'output_modeled', unique=points // 2),
        'outputComplete': first(rows, 'output_modeled', unique=points),
        'centerReady': first(rows, 'center_restart_ready'),
        'receiverConnected': first(rows, 'secondary_receiver_connected'),
        'firstGiRequest': first(rows, 'gi_sent'),
        'firstNegative': first(rows, 'gi_act_con', negative=True),
        'firstAccepted': first(rows, 'gi_act_con', negative=False),
        'firstData': first(rows, 'gi_received', unique=1),
        'lastData': first(rows, 'gi_received', unique=points),
        'giComplete': first(rows, 'gi_finished', passed=True),
        'formalChecksComplete': first(rows, 'formal_restart_verified'),
    }
    submitted = [r for r in rows if r['event'] == 'source_gi_submitted']
    if submitted:
        checkpoints.update(sourceFirstGi=submitted[0], sourceLastGi=submitted[-1])
    durations = {
        'spawnToCompleteGi': seconds(spawn, checkpoints['giComplete']),
        'firstInputToFullInput': seconds(checkpoints['inputFirst'], checkpoints['inputComplete']),
        'fullInputToFullOutput': seconds(checkpoints['inputComplete'], checkpoints['outputComplete']),
        'fullInputToCompleteGi': seconds(checkpoints['inputComplete'], checkpoints['giComplete']),
        'firstGiRequestToAccept': seconds(checkpoints['firstGiRequest'], checkpoints['firstAccepted']),
        'acceptedToCompleteGi': seconds(checkpoints['firstAccepted'], checkpoints['giComplete']),
    }
    return {
        'round': spawn.get('round', 1),
        'outputBatch': spawn.get('batchOutput'),
        'sinceForwardSpawnSeconds': {k: seconds(spawn, v) for k, v in checkpoints.items() if v},
        'durationsSeconds': {k: v for k, v in durations.items() if v is not None},
        'negativeConfirmations': sum(r['event'] == 'gi_act_con' and r['negative'] for r in rows),
        'lastGiResult': next((r for r in reversed(rows) if r['event'] == 'gi_finished'), None),
        'inputCoverageCounters': first(rows, 'input_delivery_counters'),
        'fullOutputCoverageCounters': first(rows, 'output_delivery_counters'),
        'acceptedGiResult': checkpoints['giComplete'],
        'verified': checkpoints['formalChecksComplete'] is not None,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    args = parser.parse_args()
    folder = args.directory
    events = sorted(load_lines(folder / 'timeline.jsonl'), key=lambda r: r['monoUs'])
    resources = load_lines(folder / 'resources.jsonl')
    run = json.loads((folder / 'run.json').read_text())
    start = first(events, 'formal_begin')
    spawns = [i for i, r in enumerate(events) if r['event'] == 'forward_restart_spawn']
    shutdowns = [r for r in events if r['event'] == 'joint_restart_shutdown_begin']
    setup = events[:spawns[0]] if spawns else events
    rounds = []
    for idx, pos in enumerate(spawns):
        end = spawns[idx + 1] if idx + 1 < len(spawns) else len(events)
        rows = events[pos:end]
        record = summarize_round(rows, events[pos], start['points'])
        node = first(rows, 'forward_probe_started')
        if node:
            node_pid = str(node['pid'])
            record['forwardPeakRssKiB'] = max(
                (sample['children'].get(node_pid, {}).get('VmHWM', 0) for sample in resources),
                default=0)
        if idx < len(shutdowns):
            record['jointShutdownToForwardSpawnSeconds'] = seconds(shutdowns[idx], events[pos])
        rounds.append(record)
    result = {
        'sourcePoints': start['points'],
        'initialPhases': [dict(r, sinceFixtureStartSeconds=seconds(start, r)) for r in setup
                          if r['event'].startswith('initial_') or r['event'] in
                          ('formal_begin', 'disposable_schema_ready', 'artifact_ready', 'source_and_input_seed_ready')],
        'secondsUntilFirstJointShutdown': seconds(start, shutdowns[0]) if shutdowns else None,
        'rounds': rounds,
        'processPeakRssKiB': {
            'fixture': max((r['fixture'].get('VmHWM', 0) for r in resources), default=0),
            'forward': max((p.get('VmHWM', 0) for r in resources for p in r['children'].values()), default=0),
            'mysql': max((r['mysql'].get('VmHWM', 0) for r in resources), default=0),
        },
        'run': run,
    }
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == '__main__':
    main()
