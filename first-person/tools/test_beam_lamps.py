"""The converter's lamps (tools/beam_render.py, v89, the LMP1 section; no BeamNG data needed): BeamNG's
glowMap simpleFunction as the electrics the game drives, what each lamp is for (the light it casts), which
entries draw something when on, and the lamp record's size (native/softbody.h LampDef)."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import beam_render as br  # noqa: E402

fails = 0


def check(ok, what):
    global fails
    print('%-100s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


E = br.ELECTRICS.index
check(br.lamp_terms({'brake': 0.49, 'lowhighbeam': 0.49}) == [(E('brake'), 0.49), (E('lowhighbeam'), 0.49)],
      'a table: each electric with its factor')
check(br.lamp_terms('signal_L') == [(E('signal_L'), 1.0)], 'a string: one electric at 1')
check(br.lamp_terms({'fog': 1, 'lightbar_l': 0.5, 'afterFire': 1}) == [], 'electrics the game does not drive are left out')
check(br.lamp_terms({'brake': 'x', 'reverse': 0.49, 'lowbeam': 0}) == [(E('reverse'), 0.49)], 'a factor that is no number, or 0, is left out')
check(len(br.lamp_terms({k: 1 for k in br.ELECTRICS})) == 4, 'at most four terms')

T = br.lamp_terms
kinds = [
    ('hatch_headlight', T({'lowbeam': 0.49, 'highbeam': 0.49}), br.LAMP_HEAD),
    ('hatch_taillight', T({'brake': 0.49, 'lowhighbeam': 0.49}), br.LAMP_TAIL),
    ('hatch_reverselight', T({'reverse': 0.49}), br.LAMP_REVERSE),
    ('hatch_signal_L', T({'lowhighbeam': 0.49, 'signal_L': 0.49}), br.LAMP_SIGNAL),
    ('hatch_chmsl', T({'brake': 100}), br.LAMP_OTHER),
    ('hatch_parkinglight', T({'highbeam': 1}), br.LAMP_OTHER),
    ('pessima_foglight_R', T({'lowhighbeam': 0.49}), br.LAMP_OTHER),
    ('signal_L', T('signal_L'), br.LAMP_DASH),
    ('hatch_gauges', T({'lowhighbeam': 0.6}), br.LAMP_DASH),
    ('pessima_shifter_d', T('auto_d'), br.LAMP_DASH),
    ('gavril_lamp_rear_L', T({'brake': 0.49, 'signal_L': 0.49}), br.LAMP_TAIL),
    ('gavril_lamp_front', T({'lowbeam': 0.49}), br.LAMP_HEAD),
    # v98: the ETK K-Series' tail and third brake lamps key the brake as "brakelights"; its dash telltale is "lowbeam"
    ('etkc_taillight_L', T({'brakelights': 0.49, 'lowhighbeam': 0.49}), br.LAMP_TAIL),
    ('lowbeam', T('lowbeam'), br.LAMP_DASH),
]
check(T({'brakelights': 1}) == [(E('brake'), 1.0)], 'v98: "brakelights" is the brake')
bad = [(n, br.lamp_kind(n, t), k) for n, t, k in kinds if br.lamp_kind(n, t) != k]
check(not bad, 'each lamp\'s kind from its name and electrics (headlight, tail, reverse, signal, other, dash): %s' % (bad or 'all %d' % len(kinds)))
check(br.lamp_usable({'on': 'hatch_lights_on'}) and not br.lamp_usable({'on': 'invis'}) and not br.lamp_usable({'off': 'x'}),
      'an entry draws something when on unless its "on" is invisible or missing')
check(br.LAMP.size == 80, 'the lamp record is 80 bytes, as native/softbody.h LampDef (%d)' % br.LAMP.size)
sys.exit(1 if fails else 0)
