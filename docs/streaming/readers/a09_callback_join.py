"""Reconcile catalog thread accounting with current Release lifetime tests."""
import hashlib
import json
from pathlib import Path

D = Path(__file__).resolve().parents[1]


def read(p):
    return json.loads(Path(p).read_bytes())


def checked(link):
    p = Path(link['path'])
    if hashlib.sha256(p.read_bytes()).hexdigest() != link['sha256']:
        raise ValueError(p)
    return read(p)


def normalize(report, fields):
    import copy
    selected = copy.deepcopy({k: report[k] for k in fields})
    console = selected['console_storage']
    path = console['loaded']['history_path']
    for state in ('loaded', 'visible', 'closed', 'popup'):
        row = console[state]
        if row.pop('history_path') != path:
            raise ValueError(state)
        row['requested'] -= path
    console['history_peak'] -= path
    return selected, path


def valid(snapshot, world, screen):
    gui = snapshot['gui_context_storage']
    shutdown = gui['lifecycle']['shutdown']
    return (world['callbacks'] == world['runner'] == screen['operation_extra_separate']
            and not screen['widget_callback_bytes']
            and sum(screen['screens'].values()) == screen['screen_sum']
            and gui['retired'] and not shutdown['listeners'] and not shutdown['screen_attached']
            and snapshot['main_menu_storage']['listener_retired']
            and snapshot['player_window_storage']['retired'])


def main():
    spec = read(D / 'S4_02_A09_CALLBACK_JOIN_2026_12_15.json')
    docs = {k: checked(v) for k, v in spec['links'].items()}
    gui = docs['gui']['result']
    worlds = docs['worlds']['result']['phases']
    reports = [checked(v) for v in gui['refs'] if Path(v['path']).name in ('operations.json', 'repeat.json')]
    reports += [checked(v['report']) for v in docs['capture_overlap']['runs']]
    fields = gui['fixture_sections'] + ['runner_active', 'runner_cleared', 'runner_failed', 'runner_cold',
                                       'wrapper_overlap', 'move_before_invoke_successor']
    if len(reports) != 4 or len(fields) != 23:
        raise ValueError('coverage')
    first, _ = normalize(reports[0], fields)
    paths = []
    for report in reports:
        current, path = normalize(report, fields)
        paths.append(path)
        if current != first or any(current[k]['status'] != 'PASS' for k in gui['fixture_sections']):
            raise ValueError('GUI regression')
    for phase in ('menu', 'in-game'):
        world, screen = worlds[phase], gui['phase_checks'][phase]
        if not valid(first, world, screen) or valid(first, world, dict(screen, widget_callback_bytes=832)):
            raise ValueError(phase)
        shutdown = first['gui_context_storage']['lifecycle']['shutdown']
        shutdown['listeners'] = 1
        if valid(first, world, screen):
            raise ValueError('stale listener')
        shutdown['listeners'] = 0
    print(json.dumps(dict(reports=len(reports), sections=len(fields), history_path_bytes=paths,
                          callbacks={k: v['runner'] for k, v in worlds.items()}, controls=4)))


if __name__ == '__main__':
    main()
