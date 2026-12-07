# RobotStudio panel review — TeachingPanel and LinkInfoPanel

> **Status**: record + proposal (2026-12-07). Non-authoritative by design: this is the hand-over for the
> batch that follows it. When a finding is fixed, its result moves into `robotstudio.md` (a design point,
> `F#`, `C#`, `T#`) and this file is deleted; git keeps the record.
> **Audited at**: `afd17d9d` (batch 19), working tree clean. Line numbers are from that tree; **symbol names
> are the stable citation**, so re-`grep` a name when a line has moved.
> **Scope**: `TeachingPanel` and `LinkInfoPanel` (plus `LinkEditForm`, `PanelBase`, the pose path in
> `SceneRenderView`, and the kit/model calls they make). Not the view, not the other four panels, not the
> command layer beyond the four commands these two panels dispatch.
> **Reference**: `/home/sa/vmr` (the reference tool; **outside** this repository, plaintext, no git needed).
> It is business/vocabulary reference only - no code, types or file formats are adopted from it.
> **Sources of truth already written down**: `.ai/design/robotstudio.md` (2.7, 2.10, 2.11, 2.17, 2.18,
> 2.21, 2.22, 2.28, 3.8, 3.14, 3.15, 3.19, P8, C8, C17), `.ai/backlog/robotstudio.md` (`RS1`, `RS3`,
> `RS4`, `RS7`), `.ai/research/` has no earlier robotstudio review.

## 1. Verdict and how to use this file

- The **binding to the document is right**: neither panel caches the document or a device; a click and a
  script reach the same command; the re-entrancy trap of a panel rebuilding itself from inside a slider's
  signal is handled on both sides.
- The **input layer is weak**: the two panels state the same joint in two units, the teaching slider has
  no exact entry and a coarse step for long ranges, a refused write is silent, and `LinkInfoPanel` reseeds
  its edit form on every document event (a drafted name/pose is lost).
- Nothing here contradicts the product's stated design (scene joint values are content; a panel states an
  edit, the command writes it). The gaps are robustness and consistency, not architecture - except the two
  structure candidates in §7 B2 (a `JointSlider` widget and a resolved `Subject` for the link panel).
- Use this file as follows: §2 line map -> §3 vmr facts (so vmr needn't be re-read) -> §4 current
  behaviour -> §5 findings (`T-*`) -> §6 do-not-regress list -> §7 batch plan -> §8 commands/traps ->
  §9 decisions the owner must settle before B1/B3.

## 2. Audited surfaces (line map at `afd17d9d`)

| File | Lines | Role |
|---|---|---|
| `src/apps/robotstudio/plugins/robotstudio/src/TeachingPanel.hpp` | 514 | the scene-only teaching dock, one slider per DoF |
| `src/apps/robotstudio/plugins/robotstudio/src/LinkInfoPanel.hpp` | 784 | the link information dock: four fact pages + the form + the Visual page |
| `src/apps/robotstudio/plugins/robotstudio/src/LinkEditForm.hpp` | 387 | the link name / parent / joint form (batch 19 split) |
| `src/apps/robotstudio/plugins/robotstudio/src/PanelBase.hpp` | 352 | follow/resolve/`builderDevice`/`builderLink`/`runEdit` |
| `src/apps/robotstudio/plugins/robotstudio/src/SceneRenderView.hpp` | 916 | the view both panels read; full rebuild on `changed` |
| `src/apps/robotstudio/kit/src/SceneEdit.cpp` | 124 | `kit::applyQ` (size check, no-op, exception boundary) |
| `src/apps/robotstudio/kit/src/DeviceEdit.cpp` | 779 | `kit::setJoint` and every definition edit |
| `src/apps/robotstudio/kit/sdk/robotstudio/kit/DeviceEdit.hpp` | 332 | `JointSpec`, `LinkSpec`, `DefinitionEdit` |
| `src/robotics/core/src/workcell/Device.cpp` | — | `initDevice` (BFS joint order), `getQ`/`setQ` |
| `src/robotics/core/sdk/vine/robotics/kinematics/DofInfo.hpp` | — | `isBounded()` (`lower < upper`) |
| `src/robotics/core/src/kinematics/SerialKinematics.cpp` | — | one chain's dof order (bounds source) |
| `src/robotics/core/src/kinematics/KinematicsBase.cpp` | — | `validateQ` (not called by `setQ`) |
| `src/robotics/core/sdk/vine/robotics/kinematics/State.hpp` | — | `qstate()` const returns a static empty state |

Key symbols and their current lines (teaching):

| Symbol | Line |
|---|---|
| `explicit TeachingPanel(QWidget*)` | 64 |
| seams `deviceCount/sliderCount/messageText/deviceLabel/jointLabel/sliderValue/setJointValue` | 86-140 |
| `rebuild()` declaration / definition | 143 / 471 |
| `kSteps = 10000` | 161 |
| `struct Group`, `struct SliderInfo` | 164 / 170 |
| `motionDevicesOf(const SceneSource&)` | 190 |
| `showsDevices(...)` | 212 |
| `clearRows()` | 226 |
| `buildRows(...)` | 244 |
| `addSliderRow(...)` | 293 |
| `onSliderMoved(QSlider*, int)` | 335 |
| `onSliderReleased(QSlider*)` | 354 |
| `commit(int device)` | 368 |
| `syncValues(const State&)` | 392 |
| `indexOfSlider(QSlider*)` | 412 |
| `valueOf` / `positionOf` | 423 / 429 |
| `valueText(double)` | 439 |
| `jointLabelText(...)` | 453 |
| members `message_/rows_/groups_/sliders_/updating_` | 463-470 |

Key symbols and their current lines (link info):

| Symbol | Line |
|---|---|
| `explicit LinkInfoPanel(QWidget*)` | 75 |
| seams `valueText/fieldVisible/renameTo/applyJointEdit/reparentTo/parentChoice/parentEditable` | 150-205 |
| Visual seams `visualRowCount/visualRowText/selectVisualRow/setVisualMaterialChoice/visualMaterialChoice/visualEditable/applyVisualMaterial` | 212-268 |
| `rebuild()` / `onViewStateChanged()` | 271 / 276 |
| `enum class Field`, `addPage(...)`, `captionOf(...)` | 300-432 |
| `axisText` / `limitsText` / `valueText(Joint, State*)` | 450 / 468 / 490 |
| members incl. `shown_device_/shown_link_name_/shown_visual_count_/selected_visual_/visual_editable_` | 498-521 |
| `refresh()` | 522 |
| `commitName()` / `commitParent()` / `commitJoint()` | 605 / 634 / 660 |
| `refreshVisuals(...)` / `clearVisuals()` / `onVisualSelectionChanged(...)` / `updateAssignState()` | 698 / 751 / 769 / 777 |

`LinkEditForm` symbols: ctor 58, `setLink` 143, `setNameText` 216, `clear` 223, `nameText/nameChanged`
251/257, `parentChoice/setParentChoice/parentChanged/parentEditable` 263-285, `jointChanged` 287, `joint`
303, `jointValue` 309, `addRow` 332, `addTriple` 351, members 367-386.

## 3. The reference tool (facts needed, no re-read)

Files, all under `/home/sa/vmr`:

- `scene_builder/include/vmr/scene_builder/gui/VTeachingPanel.hpp` (88 lines) and
  `scene_builder/src/gui/VTeachingPanel.cpp` (1276). The slider widget is **file-local** in that .cpp:
  `class JointSlider` at line 153, `kSliderSteps = 1000` at 58, `kValueDecimals = 4` at 59.
- `device_builder/include/vmr/device_builder/gui/VLinkInfoPanel.hpp` (238) and
  `device_builder/src/gui/VLinkInfoPanel.cpp` (1761); `device_builder/ui/VLinkInfoPanel.ui` (3587).

### 3.1 vmr `VTeachingPanel` (joint mode) - what it does

- Device combo, mode combo (Joint / End-Effector), end-effector and reference-frame combos, angle/length
  unit combos, IK-solutions combo, Set/Go Home. `Impl` at cpp 377-400; `init()` 441-541.
- Scene open/close and object add/remove keep the device/reference lists in sync (`onSceneOpened`
  542-562, `onObjectAdded` 642-660, `onObjectRemoved` 662-715, `onDeviceJointStatesChanged` 717-725).
- `JointSlider` (153-370) is a row, not a panel concern: title `J1..`, lower/upper limit labels in the
  chosen unit, a `-`/`+` auto-repeat button, a `QSlider` normalised to `0..1000`, and a `QDoubleSpinBox`
  with **4 decimals in the display unit** (`setRange`/`setSingleStep` follow the unit, `setUnit` 272,
  `applyUnit` 303). `commitValue` (324) calls `setValue` (clamped, silent) then
  `value_changed_callback`; the slider and the box **both commit on every change** (no "one write per
  gesture").
- `unitOf(AngleUnit)` = degrees (`RAD_TO_DEG`, suffix `°`, 0 decimals) or radians (`rad`, 3); length = mm
  (0) or m (3) - cpp 81-100. Unit change re-units every row and re-commits the end pose (`unitChanged`
  779-786, `applyUnits` 788-812).
- `createJointSliders` (921-999): `forEachActiveJoint` (113-133) walks the joints in Q order and skips a
  fixed joint; limits come from `VMovableJoint::getLimits()`; **a joint with no limit element is
  continuous and gets ±pi**; `JointQ(q, offset, dof).front()` - **only the first DoF of a joint is
  taught**. Copy/paste of all displayed values is wired through `VNumberListEdit`; a paste writes all
  rows then commits once.
- `sliderQ()` (1209-1229) starts from `dev->getQ()` and overwrites each active joint's first value;
  `applyQ` (1247-1276) guards `is_setting_q`, `try/catch`es `setQ` (an exception through a Qt slot would
  terminate), shows a warning, then `syncSlidersFromDevice()`; `onDeviceJointStatesChanged` ignores the
  echo while the flag is set. A device's pose in vmr is **preview/session state**, not saved content.
- End-effector mode (`commitEndSliderPose` 824-874): pose in the reference frame -> IK ->
  `solveIK`, list the solutions, select the one nearest the current q, apply; the IK combo is filled under
  `QSignalBlocker` so selecting the nearest one does not apply twice.
- Home: `setDefaultHome(getQ())` + a content-changed event; `applyQ(getDefaultHome())`.

### 3.2 vmr `VLinkInfoPanel` - what it does

- Tabs: General, Camera, Projector, Joint, Visual, Collision, Inertial (role-dependent visibility:
  `readFromRole` 838-864, `readFromJoint` 960-1022, `readJointValue` 1024-1049).
- The joint tab hides itself when the link has no joint (`readFromJoint`), and its value box is a
  **preview** bounded by the joint TYPE's global range (±360° / ±10000 mm), deliberately allowed outside
  the joint's own limits; the preview is not saved.
- Edits are **live** and per-component:
  - name `textEdited` -> `builder->setLinkName`, rollback on refusal (`onLinkNameEdited` 1460-1475);
  - parent combo excludes the child link (`onJointParentChanged` 1477-1496);
  - pose via `VPoseBoxBinding`: only the components the user changed are written
    (`onJointOriginChanged` 1498-1509) so a clamped display value never overwrites true data;
  - axis: unchanged matches the baseline; a zero axis keeps the data axis; writes back the normalized axis
    (`onJointAxisChanged` 1511-1537);
  - limits: only existing limits, single-DoF only; **lower > upper is swapped and written back**
    (`onJointLimitsChanged` 1539-1586); only changed components are stored;
  - value: `setPreviewJointValue` + `PreviewJointValueChangedEvent`, no rebuild.
- `VWheelGuard wheel_guard_{ this }` (`VLinkInfoPanel.hpp` 207) swallows wheel edits over the numeric
  boxes; `VPoseEdit`/`VNumberListEdit` provide copy/paste.
- `readFromLink` (822-837) fills under `VFlagGuard(updating_)`; `reloadLink(target_changed)` only
  overwrites the camera/projector input state when the *target* changed ("refreshing keeps what is
  typed", 725-736); a material event refreshes only the combo (`refreshMaterialCombo` 1143-1149).
- It talks to the builder through events (`publishChange(LinkChangeType, needs_geometry_refresh,
  structure_changed)`), not through a command layer.

### 3.3 What must NOT be copied

- Per-value live writes: Vine's scene q **is content** (`robotstudio.md` 2.7), so one write per drag is
  deliberate and correct here.
- Direct model writes: Vine's command layer is the one write path for every edit (`C8`); the panel only
  states values.
- The single-application tab layout and the camera/projector/inertial tabs: Vine's model has no role,
  no camera/projector, no mass/inertia (`G13`).

## 4. Current behaviour (what the two panels actually do)

### 4.1 TeachingPanel

- **Subject**: the current `RoboticsDocument` if it has a `workcell()`; otherwise it shows a sentence.
  A device document says "Teaching poses a scene, and a device definition stores no joint values" (492-500).
- **Rows**: one group per `MotionDevice` of the scene that has a non-empty `lowerBounds()`
  (`motionDevicesOf`, 190-206), one slider per degree of freedom (`buildRows`, 244-291). A fixed joint
  gets no row. Label = joint name (or "Joint"), multi-DoF adds `· n` (`jointLabelText`, 453).
- **Range**: `lower[offset]`/`upper[offset]`; `!(lo < hi)` is treated as unbounded and replaced by the
  type's teaching range `±2pi` rad or `±10000` mm (266-275). Slider positions are `0..10000` and map
  linearly (`valueOf`/`positionOf`, 423-437).
- **Gesture**: `valueChanged` moves the number; if not `updating_` and not `isSliderDown()` it commits
  (335-351). `sliderReleased` commits (354-366). So a drag or a groove click writes once; a keyboard
  step, wheel step or the test seam writes immediately.
- **Write**: builds the device's whole q from this device's sliders, calls
  `RoboticsDocument::applyJointValues` (368-390). A scene commits one content change; a device document
  fires `poseChanged` (but a device document never reaches this path - the panel has no rows for it).
  A refusal is only `VN_LOGW`-ed (383-386).
- **Sync**: `rebuild()` keeps rows while the device pointer set is unchanged (`showsDevices`, 212-224)
  and then moves the sliders to `state` values under `updating_` (`syncValues`, 392-410). `clearRows`
  hides + `deleteLater()`s, so a rebuild inside `sliderReleased` cannot delete the emitter (226-242).
- **Seams**: `deviceCount`, `sliderCount`, `messageText`, `deviceLabel`, `jointLabel`, `sliderValue`,
  `setJointValue` (86-140).

### 4.2 LinkInfoPanel

- **Subject**: `builderDevice()` = a device document's own definition, else the picture's selected device;
  `builderLink(device)` = the picked link, else the base link. Read-only in a scene
  (`definition_document = document->definitionDevice() == device`, 570).
- **Pages**: General (name, device, base frame, parent link, parent joint, virtual), Geometry (visuals,
  collisions, referenced material names), Joint (joint, type, axis, limits, current value), Visual (rows
  index/shape/material + a library combo + Apply material). The Joint page exists for every link; a base
  link simply leaves every row hidden.
- **Facts** are rewritten on every `refresh()` (522-602); a `FactRow` that carries nothing is hidden.
  `valueText` reads `state->qstate(joint).getQ(joint)`; the const `qstate` answers a static empty state for
  an unregistered joint, so a missing pose shows nothing rather than crashing.
- **Form**: `LinkEditForm::setLink` (143-232) rewrites name, parent combo, and the joint's axis/limits/
  pose on **every** refresh. The pose boxes are millimetres/degrees; the model is mm/rad. `jointChanged`
  (287-301) compares with per-field tolerances; `jointValue` (309-330) converts all fields back into one
  `JointSpec`.
- **Commits** (all through `runEdit`, 605-696): `rename_link{link,name}`, `set_link_parent{link,parent}`,
  `set_joint{joint,axis,offset,rotation,lower,upper}` (a fixed joint omits axis/lower/upper),
  `assign_visual_material{visual,material,link=shown_link_name_}`. A refusal re-runs `refresh()` so the
  fields show the definition again.
- **Visual page state**: rows are rebuilt only when `shown_device_` pointer, `shown_link_name_` or the
  visual count changes; otherwise only the material cells are rewritten (698-749). `selected_visual_` is
  the page's one carried state. The combo is rebuilt on every refresh but keeps the chosen name when it
  still exists.
- **Command effects already handled elsewhere**: `RemoveLinkCommand` re-selects the device object after
  removing a link (so the panel falls back to the base link); `add_link` selects the new link; a device
  reload replaces the `Device` object, so the view drops a selection that no longer resolves.

## 5. Findings

Severity: **P1** = wrong/misleading for a normal user today; **P2** = robustness or consistency that will
bite in a normal workflow; **P3** = polish/edge. Each finding names the violated `G#` and a proposed
regression test.

### T-1 (P1) `LinkInfoPanel` reseeds the edit form on every event; a drafted edit is lost

- **Symptom**: type a new link name or a new joint pose (not yet committed), then anything that fires
  `changed`, `poseChanged` or `selectionChanged` resets the form. Reachable without leaving the window:
  type a name, click *Apply colour* in the Materials dock (its command commits), or run
  `reload_document`. Also a selection change in the picture resets the whole form.
- **Evidence**: `LinkInfoPanel.hpp:276-279`
  ```cpp
  void onViewStateChanged() override
  {
      refresh(); // only label text and visibility change, so this is safe from inside a slider's signal
  }
  ```
  and `:601` `edit_->setLink(*link, parent_joint, definition_document, *device);` inside `refresh()`.
  `setLink` rewrites every field (`LinkEditForm.hpp:143-232`).
- **Contrast**: vmr keeps what is typed on a refresh (`reloadLink(false)`, cpp 725-736), and refreshes
  only the material combo on a material event (`refreshMaterialCombo`, 1143-1149).
- **G**: `G11`, `G3`, `G5`.
- **Fix direction**: resolve a `Subject {const Device* device; vn::String link_name; bool editable}` in
  `refresh`; call `edit_->setLink` only when the subject changed or the document committed
  (`ContentDocument::changed`); `onViewStateChanged` updates only the Value row (and the visual cells).
  If the form must follow an external definition change, add `LinkEditForm::rebase(...)` that updates the
  comparison baseline and overwrites **only fields that still equal the old baseline** (a user-modified
  field is kept).
- **Test**: `TheLinkInfoPanelKeepsATypedNameWhileAnotherPanelEdits`; `TheLinkInfoPanelOnlyRewritesTheValueRowOnAPoseChange`.

### T-2 (P1) One joint is stated in two units inside one window

- **Symptom**: the teaching slider and the link information Joint page show raw model values (rad, mm)
  with no unit; the form right below shows the same joint in degrees (and mm). Limits read `[-3.14, 3.14]`
  while the form reads `-180 / 180`. The teaching number `0.785` means 45 degrees and says nothing.
- **Evidence**: `TeachingPanel.hpp:439-443`
  ```cpp
  static QString valueText(double value)
  {
      const QLocale locale;
      return locale.toString(value, 'f', 3);
  }
  ```
  `LinkInfoPanel.hpp:450-505` (`axisText`, `limitsText`, `valueText` - `'g'` on raw model numbers);
  `LinkEditForm.hpp:190-197` (suffix `°`/`mm` and the 180/pi scale), `:95-97` (origin in `mm`, rotation in
  `°`).
- **Contrast**: vmr has one `UnitDisplay` per value (`scale`, `suffix`, `decimals`; cpp 81-100) and a
  units picker; every label carries its unit.
- **G**: `G4`, `G6`.
- **Fix direction**: one `UnitSpec`/`JointUnits` helper for the product (angle: degrees default; length:
  mm default; optional rad/m later), used by the teaching value label, the teaching type-range text, the
  link Joint page and `LinkEditForm` (the form already converts - move its constant there). Decision Q1.
- **Test**: `TheTeachingPanelShowsARevoluteJointInDegrees`; `TheLinkFactsAndTheLinkFormStateOneJointInOneUnit`.

### T-3 (P1) No exact entry, and the slider step does not match the displayed precision

- **Symptom**: 10000 steps over the whole range; for a ±10000 mm prismatic joint one step is **2 mm**,
  for ±2pi one step is ~0.00126 rad (~0.07°). The number shows 3 decimals, implying a precision the
  slider cannot reach, and there is no way to type an exact value (a scripted/known pose, e.g. 123.456 mm,
  cannot be entered).
- **Evidence**: `TeachingPanel.hpp:161` (`kSteps = 10000`), `:305` (`slider->setRange(0, kSteps)`),
  `:423-437` (`valueOf`/`positionOf` linear map), `:439` (3 decimals).
- **Contrast**: vmr's `JointSlider` pairs a 1000-step slider with a **4-decimal spin box** in the display
  unit, plus ± step buttons (cpp 153-370); the box `setRange`/`setSingleStep` follow the unit.
- **G**: `G10`, `G11`, `G4`.
- **Fix direction**: part of B2's `JointSlider` (a spin box is the exact-entry surface; the slider stays
  the coarse surface). If B1 must stay header-only, at minimum put the unit in the label and stop
  claiming 3 decimals when the step is 2 mm (or make the step proportional).
- **Test**: `AValueCanBeTypedExactly` (the spin box writes the model unit through the same commit path).

### T-4 (P2) A keyboard or wheel step commits per step, and each scene write rebuilds the whole scene

- **Symptom**: holding an arrow key on a slider writes once per repeat; every scene write is content, so
  `changed` -> `SceneRenderView::onContentChanged()` -> `buildScene()` -> `sceneFromSource()` rebuilds
  every node, and the document is dirty per step. A wheel over a slider has the same effect.
- **Evidence**: `TeachingPanel.hpp:335-351` (commit when `!isSliderDown()`), `:368-390` (one
  `applyJointValues`), `SceneRenderView.hpp:840-859` (full rebuild on `changed`).
- **G**: `G10` (cost on the interaction path), `G11`.
- **Fix direction**: coalesce keyboard/wheel steps into one commit (e.g. commit on `sliderReleased`, on
  a short timer, or on focus-out/Return); for the rebuild half, only after a measurement (`RS7`) decide
  whether a pose-only "changed" may repose instead of rebuild - do not guess it in this batch.
- **Test**: `HoldingAnArrowKeyWritesOncePerGesture` (count commits via a spy on the document).

### T-5 (P2) A refused pose write is silent and the slider diverges from the document

- **Symptom**: `commit` logs the refusal and leaves the slider at a value the document does not hold.
- **Evidence**: `TeachingPanel.hpp:383-386`
  ```cpp
  const kit::EditResult result = document->applyJointValues(*target, q);
  if (!result.ok) {
      VN_LOGW("robotstudio: posing '{}' was refused: {}", ...);
  }
  ```
  `kit::applyQ` (`SceneEdit.cpp:93-110`) checks dof size, detects a no-op and catches `Device::setQ`
  exceptions, so a refusal is rare (size mismatch, device not in the document) but real.
- **Contrast**: vmr shows a warning on a failed `setQ` (cpp 1247-1276).
- **G**: `G11`, `G6` (every other panel reports refusals through `UserIO` via `PanelBase::runEdit`).
- **Fix direction**: on `!result.ok`, report `result.reason` through `Application::current()->userIO()`
  and call `syncValues(document->state())` so the slider returns to the true pose.
- **Test**: `AFailedPoseWriteIsReportedAndTheSlidersFollowTheDocument` (remove the device, then drive a
  slider and assert the slider equals `device->getQ(state)` and the message seam).

### T-6 (P2) Wheel events edit a pose or a definition draft

- **Symptom**: scrolling a dock with the pointer over a slider (definitely) or a spin box (depending on
  focus/style) changes the value; the teaching slider then commits, so a scroll can dirty a scene; the
  link form's spin boxes can be changed without the user noticing, and a later Apply commits it.
- **Evidence**: `TeachingPanel.hpp:305` (plain `QSlider`), `LinkEditForm.hpp:81-98` (plain
  `QDoubleSpinBox`es, no event filter).
- **Contrast**: vmr installs `VWheelGuard` over its numeric input boxes (`VLinkInfoPanel.hpp:207`).
- **G**: `G11`.
- **Fix direction**: one small `WheelGuard` helper (event filter that swallows `QEvent::Wheel` unless the
  widget has focus, or always for sliders) installed on the teaching sliders and the form's boxes; the
  exact behaviour when focused stays the widget's.
- **Test**: `ScrollingOverASliderDoesNotChangeIt` (send a `QWheelEvent`, assert no change and no dirty).

### T-7 (P2) The teaching range re-implements the model rule and reads the wrong order's bounds

- **Symptom**: (a) `!(lo < hi)` is a second spelling of `DofInfo::isBounded()` (`lower < upper`), while
  the joint's own `dofInfos()` is in hand; (b) `upper[offset]` is read without the length check the loop
  applies to `lower`; (c) the panel maps **`device->joints()` (BFS over the definition)** to
  **`kinematics()->lowerBounds()` (one chain, base to end)** - two "Q orders" that coincide for the
  builder's linear chain but not for a branched definition (`add_link` accepts any parent link), where
  sliders can be limited by another joint's bounds or dropped; `kit::applyQ` only compares the total
  count, so a shifted mapping is not detected.
- **Evidence**: `TeachingPanel.hpp:258-291` (the loop and `lo/hi`), `Device.cpp` (`initDevice`: BFS from
  the base link builds `joints_`), `SerialKinematics.cpp:45-100` (bounds appended along one chain),
  `MotionDevice.cpp:60-61` (`lower_bounds_ = kinematics_->lowerBounds()`), `SceneEdit.cpp:99-102`
  (`q.size() != kinematics->dof()`).
- **G**: `G1`, `G11`, `G10`.
- **Fix direction**: read `joint->dofInfos()[dof]` (`type`, `lower`, `upper`, `isBounded()`) - the joint
  is already in the loop, and the rule exists once; keep only the q offset from the flattened order.
  Separately decide Q4 (branched definitions): support multi-chain kinematics, or refuse a parent that
  makes a second end in the builder, or state "one chain" as a kit precondition with a refusal sentence.
- **Test**: `TheTeachingRangeIsTheJointsOwnBound` (equal/finite/inverted pairs) and, after Q4, a branched
  definition case.

### T-8 (P2) `Apply joint` writes every component back; inverted limits silently become "unbounded"

- **Symptom**: (a) change one field and every axis/limit/pose component is rewritten from the displayed
  rounding (the kit also normalizes the axis); numerically small here (3/6 decimals) but it makes "Apply"
  non-idempotent for a hand-built value and contradicts vmr's explicit per-component rule; (b) the form
  accepts `lower > upper`; `kit::setJoint` stores it, `isBounded()` then says unbounded, and the Joint
  page shows "unbounded" - the user's interval silently disappeared.
- **Evidence**: `LinkEditForm.hpp:309-330` (`jointValue` reads all), `LinkInfoPanel.hpp:660-696`
  (`commitJoint` sends all), `DeviceEdit.cpp:517-561` (`setJoint`: finite check, axis normalized, limits
  stored as given), `DofInfo.hpp` (`isBounded`), `LinkInfoPanel.hpp:468-488` (`limitsText` prints
  "unbounded" per DoF).
- **Contrast**: vmr writes only changed components (`onJointOriginChanged` 1498-1509,
  `onJointLimitsChanged` 1539-1586) and swaps lower/upper, writing the fix back.
- **G**: `G10`, `G4`, `G1`.
- **Fix direction**: (a) send only components whose field differs from the baseline (the form already
  has the baseline and tolerances); (b) pick one rule for inverted limits and state it in the kit - swap
  (vmr) or refuse with a sentence - and surface it in the form; never let a stated interval become
  "unbounded" silently. Decision Q5.
- **Test**: `EditingOneJointFieldKeepsTheOthersExact`; `AnInvertedLimitIsSwappedOrRefusedVisibly`.

### T-9 (P3) A base link opens a blank Joint page

- **Symptom**: the Joint page is always added; for a link with no carrier joint every row is hidden, so
  the user sees an empty page. vmr hides the Joint tab when `jointOf(link) == nullptr`
  (`readFromJoint` 960-1022).
- **Evidence**: `LinkInfoPanel.hpp:96-100` (page added), `:578-599` (rows only when `parent_joint`).
- **G**: `G4`.
- **Fix direction**: hide/disable the Joint page when there is no joint (keep the page created; toggle
  `setTabEnabled` or `setTabVisible`).
- **Test**: `TheBaseLinkShowsNoBlankJointPage`.

### T-10 (P3) "No motion device in this scene" when devices exist without a DoF

- **Symptom**: `motionDevicesOf` filters `!lowerBounds().empty()`, so a scene with a device whose joints
  are all fixed says there is no motion device. vmr filters only an invalid device and shows it with no
  sliders.
- **Evidence**: `TeachingPanel.hpp:190-206`, `:502-507`.
- **G**: `G4`.
- **Fix direction**: distinguish "no device" from "no degree of freedom"; one sentence each.
- **Test**: `ASceneWithOnlyFixedJointsSaysThereIsNoMovableJoint`.

### T-11 (P3) No scroll area, and no device focus

- **Symptom**: the teaching panel lists every motion device of the scene; a fixture + robot + positioner
  scenario stacks all DoFs in a dock with no `QScrollArea`, so the panel can be clipped. There is no way
  to focus one device (vmr has a device combo; Vine's "all devices" is a design choice, but the height
  consequence is not handled).
- **Evidence**: `TeachingPanel.hpp:64-84` (root layout, no scroll area); `:244-291` (all devices).
- **G**: `G11`, `G4`.
- **Fix direction**: wrap the rows in a `QScrollArea` (or a fixed-height scrollable container) without
  changing the one-panel-subject rule; a device picker is a separate decision (Q6).
- **Test**: layout smoke case (a scene with several devices keeps the panel's minimum size bounded).

### T-12 (P3) Formatting: a statement glued to a closing brace

- **Evidence**: `LinkInfoPanel.hpp:664`
  ```cpp
  if (!edit_->jointChanged()) {
      return;
  }    const vn::robotics::workcell::Joint* const joint = edit_->joint();
  ```
- **Fix**: newline. No test.

### T-13 (P3) Velocity/acceleration limits are in the model but in no surface

- **Symptom**: `DofInfo` carries `velocity_limit` and `acceleration_limit` (and `SerialKinematics` copies
  them), vmr edits effort/velocity; Vine's `JointSpec` has only axis/lower/upper/offset/rotation, and the
  Joint page shows neither. `RS1` does not list them.
- **Evidence**: `DofInfo.hpp` (fields), `DeviceEdit.hpp:109-120` (`JointSpec`), `LinkInfoPanel.hpp:582-599`
  (rows), `DeviceEdit.cpp:517-561` (`setJoint`).
- **G**: `G1`, `G9` (a model field with no surface is an unfinished vocabulary), `G8` is not a reason to
  leave it: this is the model's own fact, not an invented extension.
- **Fix direction**: decide Q7 - add them to `JointSpec` + `set_joint` + the form + the Joint page, or
  write a backlog item with a trigger. Do not add a read-only row with no writer (a fact with no edit
  surface is fine only if stated).
- **Test**: `AVelocityLimitCanBeStatedAndReadBack` (if the edit path lands).

### T-14 (P3) A standalone device cannot be posed from the UI

- **Symptom**: teaching is scene-only; the link Joint page shows the current value read-only. So while
  building a device definition there is no way to move a joint and look at the pose (vmr's link panel has
  a preview value for exactly that).
- **Evidence**: `TeachingPanel.hpp:496-500` (device document message); `LinkInfoPanel.hpp:490-505`
  (read-only value); design 2.11 records the device arm (`applyJointValues` -> `poseChanged` ->
  `reposeScene`) as kept with no product surface.
- **G**: `G3`, `G8` (the capability exists, the surface does not).
- **Fix direction**: decision Q8 - a preview control on the device document (through the existing
  `applyJointValues` device arm, which fires `poseChanged` and never dirties) is the smallest consumer;
  or keep it as a recorded gap.
- **Test**: `APreviewPoseOnADeviceDocumentNeverDirtiesIt` (document-level already exists:
  `AStandaloneDeviceIsPosedAsViewStateWithoutDirtyingIt`; the GUI half would be new).

### Small observations (no separate ID needed)

- The Geometry page's `Materials` row lists `Visual::materialName()` only; a visual bound by object with
  an empty name is under-reported (`LinkInfoPanel.hpp:574-583`). The kit's assignment repairs a name-only
  visual, so a hand-built object-only visual is the edge.
- `PanelBase::builderLink` does not clamp a stale `selectedLink()` to the base link; the panel treats it
  as "nothing selected" (`PanelBase.hpp:232-250`, `LinkInfoPanel.hpp:542-560`). Remove-link re-selects the
  object, so the reachable paths are covered; a clamp would make the fallback explicit.
- `refreshVisuals` falls back to combo index 0 when the chosen material no longer exists; Apply would
  then assign the first entry if pressed without choosing (`LinkInfoPanel.hpp:710-726`). Consider leaving
  no current index (`-1`) in that case.

## 6. Verified strengths - do not regress

- No cached document/device: every event re-resolves (`PanelBase::setDocument`, `builderDevice`,
  `builderLink`).
- The one write path: the panels dispatch `rename_link` / `set_link_parent` / `set_joint` /
  `assign_visual_material` / (teaching) `RoboticsDocument::applyJointValues`; no widget mutates a
  definition (`C8`).
- P8/C17 handled on both sides: `TeachingPanel` keeps its rows when the device set is unchanged and
  `deleteLater()`s the rest; `LinkInfoPanel` rewrites text, keeps the visual rows by
  device+link name+count, and blocks signals while rebuilding.
- `LinkInfoPanel`'s Value row is safe for an unregistered joint (`State::qstate` const -> static empty).
- `TeachingPanel`'s write is exception-safe: `kit::applyQ` checks the size, detects a no-op and catches
  `Device::setQ`.
- `LinkInfoPanel`'s form commit path reverts on refusal (explicit `refresh()`), and a no-op edit is not
  dispatched (`jointChanged` / `nameChanged` / `parentChanged` guards).
- The scene pose is content and dirties the document - the product rule (2.7), not a bug.

## 7. Proposed batches

Order matters: B1 is small and independent; B2 changes structure; B3 needs decisions first. Do not run
the full `ctest` (see §8).

### B1 - consistency and robustness (no new widget, no behaviour redesign)

Files: `TeachingPanel.hpp`, `LinkInfoPanel.hpp`, `LinkEditForm.hpp`, one new plugin-private header for
units and one for the wheel guard (header-only, no CMake reconfigure), and `robotstudio.md` (a design
point + `C`/`T`).

Steps:

1. **Unit helper** (`UnitSpec`: `scale`, `suffix`, `decimals`; `jointUnit(DofType)` -> degrees/mm by
   default). Use it for `TeachingPanel::valueText`, the type-range text, `LinkInfoPanel`'s
   `axisText/limitsText/valueText`, and `LinkEditForm`'s scale/suffix constants (move, do not duplicate).
   No units picker yet (Q1).
2. **Failure feedback + resync** in `TeachingPanel::commit` (`UserIO` + `syncValues`).
3. **Wheel guard** helper, installed on the teaching sliders and the form's spin boxes.
4. **`isBounded()` single source** and a bounded `upper[offset]` read in `TeachingPanel::buildRows`.
5. **Wording**: the fixed-joint-only scene sentence; hide the blank Joint page (T-9).
6. **Style**: the glued `}    const` (T-12).

Tests (add to `tests/test_gui/RobotStudioTest.cpp`; keep names in the product's style):
`TheTeachingPanelShowsARevoluteJointInDegrees`,
`TheLinkFactsAndTheLinkFormStateOneJointInOneUnit`,
`AFailedPoseWriteIsReportedAndTheSlidersFollowTheDocument`,
`ScrollingOverASliderDoesNotChangeIt`,
`TheBaseLinkShowsNoBlankJointPage`,
`ASceneWithOnlyFixedJointsSaysThereIsNoMovableJoint`.

Verify: the RobotStudioTest body of `test_gui` and `test_robotstudio`; `check_translations` (a new
literal); the `.ai` gates; `check_comment_blocks` / `check_include_hygiene` (new headers).

### B2 - structure (after B1)

Steps:

1. **Extract `JointSlider`** (plugin-private header, header-only like the other panels): title, limit
   labels in the display unit, `QSlider` + `QDoubleSpinBox` (4 decimals) + ± step buttons, copy/paste
   optional, `setValue` silent, `onCommit` fired once per gesture (drag end, Return, focus-out, step
   button release; keyboard/wheel coalesced). `TeachingPanel` keeps only "which devices -> which rows"
   and the write.
2. **`LinkInfoPanel` `Subject`**: resolve `{device pointer, link name, editable}` in `refresh()`; call
   `setLink` only when the subject changed or content changed; `onViewStateChanged` updates only the
   Value row and the visual cells (fixes T-1). If a form must reflect an external install, use the
   rebase rule from T-1.
3. Optional, only if it falls out cheaply: one `builderSubject()` in `PanelBase` (device + link +
   "nothing" sentence), used by `LinkInfoPanel` and `LinkListPanel`.

Tests: `AValueCanBeTypedExactly`, `HoldingAnArrowKeyWritesOncePerGesture`,
`TheLinkInfoPanelKeepsATypedNameWhileAnotherPanelEdits`,
`TheLinkInfoPanelOnlyRewritesTheValueRowOnAPoseChange`, plus the existing 35 cases unchanged.

### B3 - decisions (each is its own batch; do not mix with B1/B2)

- **Q4 branched devices**: multi-chain kinematics vs builder refusal vs a kit precondition.
- **Q5 inverted limits**: swap (vmr) vs refuse; one place (kit) owns it.
- **Q7 velocity/acceleration**: `JointSpec` + `set_joint` + form/page, or a backlog item with a trigger.
- **Q8 device pose preview**: add a preview row/panel for a device document, or keep the recorded gap.
- **Q2 precision**: whether the spin box is enough or the slider step must also become proportional.
- **Q6 device picker + scroll**: keep "all devices" but make it scroll; a picker is separate.
- **Q1 units**: per-panel picker (vmr), a product default (degrees/mm), or both (default + picker).

## 8. Build, test, gate commands and traps

- Build (preferred): the CMake Tools build target for the plugin + the two test binaries. A new **.cpp**
  needs `cmake -S . -B build` first (`vn_add_library`/`vn_add_plugin` glob without `CONFIGURE_DEPENDS`); a
  new **header** does not. If a new `.cpp` joins the plugin, also edit
  `tests/test_gui/CMakeLists.txt` - it lists the plugin's command/openers sources explicitly - and
  reconfigure.
- Tests (scope rule): run only `test_robotstudio` and `test_gui` (via the CMake Tools test runner or
  `ctest -R 'test_robotstudio|test_gui' < /dev/null`). `test_gui` sets `QT_QPA_PLATFORM=offscreen`; a
  direct `./bin/test_gui` fails two window-geometry cases on this box, so use `ctest`. Never run the full
  68-entry suite for this batch.
- Gates after any `.ai` edit: `python3 scripts/check_ai_docs.py --strict`,
  `python3 scripts/check_design_docs.py`, `python3 scripts/check_cross_refs.py`; after header edits also
  `check_comment_blocks`, `check_include_hygiene`, `check_header_symbols`, `check_api_style`; a new UI
  literal needs `check_translations` and a finished `lupdate` entry.
- Translation: run `/usr/lib/qt6/bin/lupdate -locations none -no-obsolete
  src/apps/robotstudio/plugins/robotstudio/src -ts
  src/apps/robotstudio/plugins/robotstudio/res/translations/robotstudio_zh_CN.ts` and translate every
  `type="unfinished"` entry; `lrelease` fails the gate otherwise. `translate()` arguments must be
  **literals at the call site** for `lupdate`.
- `vn::String` is `char8_t`: write `vn::String(u8"text")`, never `vn::String("text")`; build numbers with
  `vn::String::number`.
- vmr is outside the repo and is a record, not a source: do not copy code, types or formats; use its
  vocabulary and its rules as evidence only.
- The scene pose path is content (`2.7`): a teaching write dirties; do not "fix" that by making it view
  state. If keyboard coalescing lands, it changes the number of content changes, not whether the pose is
  content.
- Kit ABI: this batch is plugin-private only (headers + panels), no SDK signature changes, so
  `ROBOTSTUDIO_KIT_ABI_VERSION` stays `3u`. If `JointSpec`/`set_joint` grows (Q7), that is an additive
  struct/function change and still no bump unless an existing layout changes.

## 9. Open questions for the owner (needed before B1/B3)

- **Q1 units**: picker per panel (vmr), a fixed product default (degrees, mm), or default + picker?
- **Q2 precision**: spin box sufficient, or slider step also proportional to the range?
- **Q3 started pose**: should keyboard steps dirty immediately? (Today they do; drags write once.)
- **Q4 branched definitions**: support them in kinematics, or refuse a second end in `add_link`?
- **Q5 inverted limits**: swap and show the fix, or refuse with a sentence; who owns the rule (kit)?
- **Q6 all devices vs a picker**: keep the "all devices" surface and add scrolling, or add a device
  picker like vmr?
- **Q7 velocity/acceleration limits**: expose them, or write a backlog item with a trigger?
- **Q8 device pose preview**: add a UI entry for a device document (the `poseChanged` arm already
  exists), or keep it recorded as a gap?

## 10. Pointers

- Design: `.ai/design/robotstudio.md` 2.7 (a scene's q is content), 2.10 (panels and the subscription
  shape), 2.11 (the pose write and the device arm), 2.17 (builder panels and one selection rule),
  2.18/2.21/2.22 (link edits, visual material, re-parenting), 2.28 (fact rows / one widget per header),
  3.8 (the teaching panel), 3.14/3.15/3.19 (link information, link edit, visual material), P8/C8/C17.
- Backlog: `.ai/backlog/robotstudio.md` `RS1` (definition editing), `RS3` (undo), `RS4` (IK/end-effector
  teaching), `RS7` (incremental scene updates - the trigger for T-4's rebuild half).
- The vmr facts are recorded in this file (§3) and summarized in `/memories/repo/vmr-reference.md`.
- Batch history (what landed and why) is in `/memories/repo/vine-robotstudio.md`; batch 19 is the last
  entry before this review.
