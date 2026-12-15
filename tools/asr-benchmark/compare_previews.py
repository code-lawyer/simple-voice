"""Alternate two isolated Windows test hosts. Use public/test audio only.

The baseline host and its worker remain unchanged. Copy the new integration
runner to both build directories first. Supply raw mono 16 kHz PCM16 paths.
"""
import argparse
from contextlib import contextmanager
import csv
import hashlib
from pathlib import Path
import subprocess


def run(build, name, output):
    root = build.resolve()
    return subprocess.Popen([root / 'voiceime_engine_integration.exe', output / name,
                             '--replay-stream'], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            encoding='utf-8', cwd=root, errors='strict', bufsize=1)


def play(process, path):
    print(str(path.resolve()), file=process.stdin, flush=True)
    for line in process.stdout:
        if line.startswith('REPLAY\t'):
            return line.rstrip('\n').split('\t', 6)[1:]
    raise RuntimeError('Test host exited before reporting a confirmed preview')


@contextmanager
def host(build, name, output):
    process = run(build, name, output)
    try:
        yield process
    finally:
        process.stdin.close()
        try:
            code = process.wait(timeout=12)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            raise
        if code:
            raise RuntimeError(f'{name} exited with {code}')


def fingerprint(audio):
    data = audio.read_bytes()
    return len(data) / 32000, hashlib.sha256(data).hexdigest()


def measure(file, name, process, folder, audio, trial, count, require_log, identify_audio=False):
    identity = fingerprint(audio) if identify_audio else ()
    row = play(process, audio)
    if identity and identity != fingerprint(audio):
        raise RuntimeError(f'PCM changed during replay of {audio.name}')
    paths = list(folder.glob('replay-*/inference.log'))
    logs = paths[0].read_text(encoding='utf-8').splitlines() if paths else []
    if require_log and (len(paths) != 1 or len(logs) != count):
        raise RuntimeError(f'Missing or stale {name} diagnostics for trial {trial}')
    csv.writer(file).writerow([trial, name, audio.name, *row, logs[-1] if logs else '', *identity])
    file.flush()


def blocks(args, output, file):
    # Two copies of the ASR and 4B models can exceed VRAM. Release all
    # workers between builds. Alternate AB, BA and warm up every new host.
    for block in range(args.rounds):
        names = ('baseline', 'candidate')
        for name in (names if block % 2 == 0 else reversed(names)):
            folder = f'{name}-{block}'
            with host(getattr(args, name), folder, output) as process:
                for i in range(-args.warmup, len(args.audio)):
                    trial = i - block * args.warmup if i < 0 else block * len(args.audio) + i
                    measure(file, name, process, output / folder, args.audio[i % len(args.audio)],
                            trial, i + args.warmup + 1, True, identify_audio=True)
                    print('finished', name, trial, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('baseline', type=Path)
    parser.add_argument('candidate', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('audio', type=Path, nargs='+')
    parser.add_argument('--rounds', type=int, default=20)
    parser.add_argument('--warmup', type=int, default=6)
    parser.add_argument('--blocks', action='store_true',
                        help='Run one host at a time. Both builds must supply diagnostics.')
    args = parser.parse_args()
    if args.rounds < 1 or args.warmup < 0:
        parser.error('Expected positive rounds and a nonnegative warmup')
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    with (output / 'measurements.csv').open('w', encoding='utf-8', newline='') as out:
        columns = ['trial','build','audio','first_frame_ms','draft_ms','preview_ms',
                   'visible_ms','receipt_ms','confirmed','diagnostics']
        if args.blocks:
            columns.extend(['seconds','pcm_sha256'])
        csv.writer(out).writerow(columns)
        if args.blocks:
            return blocks(args, output, out)
        with host(args.baseline, 'baseline', output) as baseline, \
                host(args.candidate, 'candidate', output) as candidate:
            peers = {'baseline': baseline, 'candidate': candidate}
            for i in range(-args.warmup, args.rounds * len(args.audio)):
                audio = args.audio[i % len(args.audio)]
                for name in (peers if i % 2 == 0 else reversed(peers)):
                    measure(out, name, peers[name], output / name, audio, i, i + args.warmup + 1,
                            name == 'candidate')
                print('finished pair', i, flush=True)


if __name__ == '__main__':
    main()
