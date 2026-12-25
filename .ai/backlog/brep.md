# brep backlog

> Only items that are **not done and carry a trigger condition**; a finished item is deleted, and so is one that is
> decided against (the reason goes to an ADR).
> Current design: `../design/brep-operations.md`.

## 1. Booleans and sewing

- **Trigger**: a concrete need appears (a robot link's difference, an assembly fuse, a capsule).
- **What**: `TKBO` / `TKBool`, switched on through `vn_link_opencascade(... BOOLEANS)`; not introduced before the need
  appears.

## 2. Edges and vertices in the tessellated model

- **Trigger**: a consumer needs B-rep edges or vertices as model data (wireframe display, edge highlight, vertex
  picking), and `models` has a curve geometry to put them in.
- **What**: `tessellateToModel()` carries faces only, one node and one mesh entry per face; `TessellationOptions::edges` is
  the option that selects edge output, and an edge would become a node of its own built from the same topology walk.
