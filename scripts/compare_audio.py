#!/usr/bin/env python3
# compare_audio — measured fidelity check: psgaudio output vs the MAME 0.264 reference.
#
# The PSG output is unipolar and the two pipelines resample differently (psgaudio uses
# linear interpolation 1 MHz->48 kHz; MAME's sound_stream uses its own resampler), and the
# run lengths differ by a frame or two, so a sample-exact diff is not the right metric. The
# robust measure is the ENVELOPE: RMS per 10 ms window. If the temporal structure of the two
# signals correlates ~1.0, the audio content (when sound happens, its loudness contour) matches.
#
# Capture the MAME reference headlessly with the SOFTWARE video renderer (the dummy-SDL and
# Xvfb+OpenGL paths fail / are far too slow for wbml):
#   ~/mame-src/mame wbml -rompath ~/mame/roms -video soft -wavwrite /tmp/wbml_ref.wav \
#       -nothrottle -seconds_to_run 15
# (MAME writes 48 kHz stereo; wbml routes both PSGs to "mono" @0.50 so L==R.)
#
# Usage: compare_audio.py <mame.wav> <psgaudio.wav> [win_ms]
import sys, wave, struct, math

def load_mono(path):
    w = wave.open(path); n = w.getnframes(); ch = w.getnchannels(); rate = w.getframerate()
    s = struct.unpack('<%dh' % (n * ch), w.readframes(n))
    if ch == 1:
        return list(s), rate, 1.0
    L, R = s[0::2], s[1::2]
    same = sum(1 for a, b in zip(L, R) if a == b) / n if n else 1.0
    return [(a + b) // 2 for a, b in zip(L, R)], rate, same

def envelope(samples, rate, win_ms):
    win = max(1, int(rate * win_ms / 1000)); e = []
    for i in range(0, len(samples), win):
        c = samples[i:i + win]; e.append(math.sqrt(sum(x * x for x in c) / len(c)))
    return e

def span(samples, rate):
    nz = [i for i, v in enumerate(samples) if abs(v) > 50]
    return (nz[0] / rate, nz[-1] / rate) if nz else (0.0, 0.0)

def main():
    if len(sys.argv) < 3:
        print("usage: compare_audio.py <mame.wav> <psgaudio.wav> [win_ms]"); return 2
    mame_path, ours_path = sys.argv[1], sys.argv[2]
    win_ms = float(sys.argv[3]) if len(sys.argv) > 3 else 10.0
    mame, mr, same = load_mono(mame_path)
    ours, orr, _    = load_mono(ours_path)
    print("MAME: %d samp @%d (%.2fs)  L==R=%.1f%%" % (len(mame), mr, len(mame) / mr, 100 * same))
    print("OURS: %d samp @%d (%.2fs)" % (len(ours), orr, len(ours) / orr))
    me, oe = envelope(mame, mr, win_ms), envelope(ours, orr, win_ms)
    m = min(len(me), len(oe)); me, oe = me[:m], oe[:m]
    mm, mo = sum(me) / m, sum(oe) / m
    cov = sum((a - mm) * (b - mo) for a, b in zip(me, oe))
    sm = math.sqrt(sum((a - mm) ** 2 for a in me)); so = math.sqrt(sum((b - mo) ** 2 for b in oe))
    corr = cov / (sm * so) if sm * so else 0.0
    print("envelope(%gms RMS) correlation: %.4f over %d windows" % (win_ms, corr, m))
    print("MAME nz span: %.2f..%.2fs   OURS nz span: %.2f..%.2fs" % (*span(mame, mr), *span(ours, orr)))
    # A faithful match reproduces the loudness contour; >=0.99 is the observed bar.
    ok = corr >= 0.99
    print("RESULT: %s (correlation %.4f %s 0.99)" % ("PASS" if ok else "FAIL", corr, ">=" if ok else "<"))
    return 0 if ok else 1

if __name__ == "__main__":
    sys.exit(main())