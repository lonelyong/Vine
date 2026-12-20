# Bug: Joint(FrameType) pre-sized DofInfos that disagreed with its frame type

- **Status**: Fixed (2026-12-17); `WorkcellTest.JointDofInfosFromType` covers it.
- **Found**: 2026-12-17
- **Module**: `src/robotics/core/workcell`
- **Files**: `Joint.hpp`

## Symptom and impact

`Joint(FrameType::PrismaticJoint)` and `Joint(FrameType::PlanarJoint)` pre-sized `dof_infos_` with default
`DofInfo` values, whose `type` is `RevoluteJoint` and whose `axis` is the zero vector. A caller that set only the
limits on such a joint got a prismatic frame whose dof turned, and a planar frame with three zero-axis revolute
dofs — the frame type and its dof list disagreed before any edit.

## Root cause

The constructor sized the vector to `dof()` but never seeded the per-dof motion type or axis that `FrameType`'s
comment defines (`Prismatic` = 1 DoF [x], `Revolute` = [theta], `Planar` = [x y theta]).

## Fix

`Joint(FrameType)` now seeds each dof with the motion type and axis its frame type names: prismatic → x prismatic,
revolute → z revolute, planar → x prismatic, y prismatic, z revolute.

## Verification

- `WorkcellTest.JointDofInfosFromType`: asserts sizes and the default dof types/axes for all four joint types.

## Design constraints

- `G1`: the frame type and its dof list must not be two contradictory definitions of the joint.
- `G4`: a pre-sized dof must be usable as the type it describes, not a zero-axis revolute placeholder.
