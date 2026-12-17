import argparse
import json
from pathlib import Path

from PIL import Image, ImageChops


def compare(reference, current, report, tolerance, max_fraction):
    report.mkdir(exist_ok=True, parents=True)
    measurements = []
    for surface in ('home', 'toolbar', 'menu', 'history', 'shortcuts'):
        for background in ('black', 'white', 'photo', 'text'):
            name = f'{surface}-{background}.png'
            with Image.open(reference / name) as a, Image.open(current / name) as b:
                if a.size != b.size:
                    measurements.append({'image': name, 'before': a.size, 'after': b.size, 'pass': False})
                    a.convert('RGB').save(report / f'before-{name}')
                    b.convert('RGB').save(report / f'after-{name}')
                    continue
                delta = ImageChops.difference(a.convert('RGB'), b.convert('RGB'))
                r, g, blue = delta.split()
                max_delta = ImageChops.lighter(ImageChops.lighter(r, g), blue)
                changed = sum(max_delta.histogram()[tolerance + 1:]) / (a.width * a.height)
                delta.point(lambda v: min(255, 4 * v)).save(report / f'diff-{name}')
                measurements.append({'image': name, 'size': a.size, 'fraction': changed, 'pass': changed <= max_fraction})
    (report / 'measurements.json').write_text(json.dumps(measurements, indent=2), encoding='utf-8')
    for item in measurements:
        if not item['pass']:
            print(json.dumps(item))
    return all(item['pass'] for item in measurements)


def main():
    parser = argparse.ArgumentParser(description='Compare Cropo desktop screenshot matrices.')
    parser.add_argument('reference', type=Path)
    parser.add_argument('current', type=Path)
    parser.add_argument('report', type=Path)
    parser.add_argument('--channel-tolerance', default=3, type=int)
    parser.add_argument('--max-fraction', default=0.01, type=float)
    args = parser.parse_args()
    if not 0 <= args.channel_tolerance < 255 or not 0 <= args.max_fraction <= 1:
        parser.error('Tolerance must be 0–254 and max fraction must be 0–1.')
    return 0 if compare(args.reference, args.current, args.report, args.channel_tolerance,
                        args.max_fraction) else 1


if __name__ == '__main__':
    raise SystemExit(main())
