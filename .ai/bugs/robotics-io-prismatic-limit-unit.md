# Bug: a prismatic joint's limits ignore the file's length unit

- **Status**: Fixed (2026-12-02); `DeviceIOTest.PrismaticLimitsFollowTheFileUnit` covers the XML path, and `urdf2vine`
  was verified on a prismatic URDF.
- **Found**: 2026-12-02
- **Module**: `src/robotics/io`, `tools/urdf2vine`
- **Files**: `XmlIOBase.cpp`, `tools/urdf2vine/main.cpp`

## Symptom and impact

A device file in metres loads with every length in millimetres except a prismatic joint's limits: `lower`, `upper`,
`velocity` and `acceleration` keep the file's numbers, so the travel range is 1000x too small and the maximum speed and
acceleration 1000x too low. Export has the mirror defect: a metre file written from the in-memory model states a
prismatic range in millimetres under a `length_unit="m"` tag. `urdf2vine` (URDF is metres, output is millimetres) had
the same defect for the same four fields.

A prismatic joint variable is a length (velocity: length/second, acceleration: length/second squared), so these numbers
belong to the file's unit like a pose translation; a revolute joint variable is an angle and its limits are radians.

## Root cause

`parseJoint`/`exportJoint` scaled the dof origin and left the limits untouched (`XmlIOBase.cpp`), and `urdf2vine`
scaled `parseOrigin` by `kMmPerM` but copied `<limit>` raw (`main.cpp`). The unit rule was read as "poses and sizes"
and not as "the joint variable's own limits", and the same omission existed in both writers - the exported file then
disagreed with its own unit tag, which is exactly the drift the one-rule-per-direction contract exists to prevent.

## Fix

Both directions scale `lower`/`upper`/`velocity`/`acceleration` only when the dof is prismatic; revolute limits stay
radians. `DofInfo` now states the unit of each field, and `urdf2vine` applies `kMmPerM` the same way. The workcell/device
design page (F1/C1 and 6.2) lists prismatic limits in the unit rule.

## Verification

- `DeviceIOTest.PrismaticLimitsFollowTheFileUnit`: a metre file with one revolute and one prismatic joint loads as
  `100/500` mm and `200/400` mm/s, mm/s^2, while the revolute limits stay `-1.5/1.5`; a metre save writes
  `0.1/0.5/0.2/0.4`; a reload returns the same in-memory values.
- `urdf2vine` on a prismatic URDF (`origin 0.5 m`, limits `0.1..0.5 m`, velocity `0.2 m/s`, acceleration `0.4 m/s^2`)
  writes `500`, `100..500`, `200`, `400` in the generated device XML.

## Design constraints

- `G1`: "a length" has one definition; a joint limit that is a length is not a different kind of number.
- `G6`: the same unit rule must hold at every writer and reader; fixing one site and leaving the other is how the file's
  numbers and its tag diverge.
