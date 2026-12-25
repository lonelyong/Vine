# brep backlog

> Only items that are **not done and carry a trigger condition**; a finished item is deleted, and so is one that is
> decided against (the reason goes to an ADR).
> Current design: `../design/brep-operations.md`.

## 1. Booleans and sewing

- **Trigger**: a concrete need appears (a robot link's difference, an assembly fuse, a capsule).
- **What**: `TKBO` / `TKBool`, switched on through `vn_link_opencascade(... BOOLEANS)`; not introduced before the need
  appears.

## 2. Edges and vertices in the model conversion

- **Trigger**: a consumer needs B-rep edges or vertices as model data (wireframe display, edge highlight, vertex
  picking).
- **What**: `modelFromBrep()` carries faces only, one mesh entry per face; edges and vertices would become further
  entries built from the same topology walk.
