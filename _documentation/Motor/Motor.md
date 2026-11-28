# Q100C CST rear hub motor

The retrofit uses a Q100C CST geared rear hub motor with a nominal 36 V / 350 W rating. The project notes list 135 mm rear dropout spacing, 36 spoke holes, a mass of 2.1 kg, an internal reduction of 14.2:1 and 16 rotor poles. The archived specifications list compatibility with rim and disc brakes, and waterproof connector options with or without Hall connections.

The seller notes pair the 201 rpm version with 24–28 inch and 700C wheels and the 328 rpm version with 16–24 inch wheels. They describe a bare motor supplied with its cable and screws.

## References

- [Q100C CST load and performance curves](files/Q100C-Curve.pdf)
- [Q100C CST dimension drawing](files/Q100CST%20Outline.pdf)
- [Hub-motor teardown photos](files/1/readme.md)
- [Archived VESC application configuration](files/250907vesc_appconf.xml). This is a reference snapshot of application settings. The firmware does not load it.

## Motor cable notes

| Connection | Recorded wire color |
| --- | --- |
| Phase A | Green |
| Phase B | Yellow |
| Phase C | Blue |
| Rotation pulse, one per turn | White |
| Hall H1 | Orange |
| Hall H2 | Yellow |
| Hall H3 | Green |

The phase and Hall groups reuse colors. See the [retrofit wiring](../Wiring.md) for the full connections.
