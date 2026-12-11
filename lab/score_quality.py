"""Score the saved call recordings with PESQ NB and non-personalized DNSMOS P.835."""

import argparse
import hashlib
import json
import subprocess
from pathlib import Path

import numpy as np
import onnxruntime as ort
from pesq import pesq

PESQ_RATE = 8000
DNSMOS_RATE = 16000
DNSMOS_WINDOW = 9.01
DNSMOS_MODEL = Path(__file__).with_name('sig_bak_ovr.onnx')
# Порядок выходов модели Microsoft — SIG, BAK, OVRL.
DNSMOS_CALIBRATION = {
    'sig': (-0.08397278, 1.22083953, 0.0052439),
    'bak': (-0.13166888, 1.60915514, -0.39604546),
    'ovrl': (-0.06766283, 1.11546468, 0.04602535),
}


def read_pcm(path, rate):
    # SoX приводит все записи к общей частоте. -D отключает добавление
    # дизеринга, чтобы вход метрики оставался воспроизводимым.
    result = subprocess.run(
        ['sox', '-D', str(path), '-c', '1', '-t', 'raw', '-e', 'signed-integer',
         '-b', '16', '-L', '-', 'rate', '-v', str(rate)],
        check=True, stdout=subprocess.PIPE,
    )
    samples = np.frombuffer(result.stdout, dtype='<i2').astype(np.float32) / 32768
    if samples.size == 0:
        raise ValueError(f'Empty audio: {path}')
    return samples


def dnsmos(session, audio):
    window = round(DNSMOS_WINDOW * DNSMOS_RATE)
    while audio.size < window:
        audio = np.tile(audio, 2)

    # Повторяем число окон из dnsmos_local.py. Шаг составляет одну секунду.
    hops = int(audio.size // DNSMOS_RATE - DNSMOS_WINDOW) + 1
    calibrated = []
    for start in range(0, hops * DNSMOS_RATE, DNSMOS_RATE):
        segment = audio[start:start + window][np.newaxis, :]
        raw = session.run(None, {'input_1': segment})[0][0]
        calibrated.append([np.polyval(coeffs, value)
                           for coeffs, value in zip(DNSMOS_CALIBRATION.values(), raw, strict=True)])
    means = np.mean(calibrated, axis=0)
    scores = {key: round(float(value), 4)
              for key, value in zip(DNSMOS_CALIBRATION, means, strict=True)}
    return scores | {'windows': hops}


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def evaluate(examples, model, datasets, modes):
    options = ort.SessionOptions()
    options.intra_op_num_threads = 1
    session = ort.InferenceSession(str(model), sess_options=options,
                                   providers=['CPUExecutionProvider'])
    results = {
        'pesq': {'mode': 'nb', 'sample_rate_hz': PESQ_RATE, 'package_version': '0.0.4'},
        'dnsmos': {'variant': 'P.835 (non-personalized)', 'sample_rate_hz': DNSMOS_RATE,
                   'model_sha256': sha256(model)},
        'datasets': {},
    }
    for dataset in datasets:
        folder = examples / dataset
        reference = folder / 'reference.wav'
        clean = read_pcm(reference, PESQ_RATE)
        call_results = {}
        for codec in ('g711', 'amr-wb', 'evs'):
            codec_results = {}
            for mode in modes:
                wav = (folder / codec / mode / 'received.wav' if dataset == 'synthetic'
                       else folder / codec / f'received-{mode}.wav')
                pesq_score = float(pesq(PESQ_RATE, clean, read_pcm(wav, PESQ_RATE), 'nb'))
                mos = dnsmos(session, read_pcm(wav, DNSMOS_RATE))
                if not all(np.isfinite([pesq_score, mos['sig'], mos['bak'], mos['ovrl']])):
                    raise ValueError(f'Non-finite score for {wav}')
                codec_results[mode] = {
                    'wav': wav.relative_to(examples).as_posix(),
                    'sha256': sha256(wav),
                    'pesq_nb': round(pesq_score, 4),
                    'dnsmos': mos,
                }
            call_results[codec] = codec_results
        results['datasets'][dataset] = {'reference_sha256': sha256(reference), 'codecs': call_results}
    return results


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--examples-dir', type=Path, default=Path('examples'))
    parser.add_argument('--model', type=Path, default=DNSMOS_MODEL)
    parser.add_argument('--dataset', action='append', choices=('synthetic', 'recorded'),
                        help='Dataset to score (may be repeated, defaults to synthetic)')
    parser.add_argument('--include-webrtc', action='store_true',
                        help='Also score the webrtc-ns recordings')
    parser.add_argument('--include-deepfilter', action='store_true',
                        help='Also score the deepfilter recordings')
    parser.add_argument('--include-speexdsp', action='store_true',
                        help='Also score the speexdsp recordings')
    args = parser.parse_args()
    datasets = dict.fromkeys(args.dataset or ['synthetic'])
    modes = ('bypass', 'rnnoise', 'webrtc-ns') if args.include_webrtc else ('bypass', 'rnnoise')
    if args.include_deepfilter:
        modes += ('deepfilter',)
    if args.include_speexdsp:
        modes += ('speexdsp',)
    print(json.dumps(evaluate(args.examples_dir, args.model, datasets, modes), indent=2, allow_nan=False))
