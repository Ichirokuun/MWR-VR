# Full-body models and first-person shadows

`vr_fullBody` draws the player's torso and legs and casts their shadow
(`full_body_runtime.cpp`). This page covers what selects the model and which
shadows the body, hands and held weapons cast.

## Body model

The hand model chosen by the level script identifies the player. A mod's body with
the same name wins: `h1_gfl_ump40_viewhands` selects `h1_gfl_ump40_viewbody`, then
`..._body`, then `..._worldbody`, and `..._head` for the head's shadow. Everything
else uses the ordinary ranking of soldiers.

First-person "viewbody" models hang their arms from `tag_view`/`tag_torso`, beside
the pelvis. `attach_loose_arms` joins that branch to the chest and normalizes the
bind pose. Ordinary models keep their hierarchy and bind pose unchanged. These
bodies may also leave out `j_spine4`, `j_neck` or a single root bone; the highest
spine bone then carries the chest.

A viewbody has the same hands as the VR ones. `prepare_skinned_body_cut` removes its
forearms. If a surface of the nearest LOD cannot be cut, `fold_arms` keeps the upper
arms, turns the forearms back inside them and places the hands inside the chest, so two
pairs of hands are never shown and the shoulders still meet the VR arms. The shadow copy
keeps the real arm pose either way.

The MWR host has no mod loader (see [host adaptations](mwr-host-adaptations.md)),
so such models are found only if something else loads their zone.

`vr_bodyBackOffset` (metres, -0.1 to 0.3, default 0, saved) moves the body further
back from the eyes.

## Hands and held weapons

`vr_firstPersonShadows` (Launcher > Personalization > Body, default on) submits each
visible hand object a second time as an ordinary world object, scene numbers 4012
(left or both empty) and 4013 (right). `scene_dobj_visibility.hpp` removes these
copies from the eyes after native visibility. The first-person submission does not
change, so held grenades, knives and magazines are not affected.

## Lamps

Sun shadows accept any scene object. A lamp draws only objects linked to it in
`GfxWorld::primaryLightEntityShadowVis`, which the game fills for its own entities.
`lamp_shadow.cpp` links the body, its head and the hand copies to lamps in reach.

The table is found through the asset pools with offsets from the public H1
zonetool. Before writing, the light counts of both worlds must agree and the unused
scene numbers must be empty; otherwise nothing is written. Only lamps placed in the
level are covered, not effect lights.

## Diagnostics and acceptance

`vr_fullbody_status` reports the selected body and hands, better matches which were
rejected and why, the mod bodies loaded in the level, and the lamp table state,
linked objects and lamps in reach. The skeletons of rejected matches are saved to
`minidumps/overlord-body.txt`.
`native_high` should stay close to zero.

`tests/vr/full_body_tests.hpp` covers skeletons, model names, eye suppression and the
lamp table. It does not establish native behavior. In the headset, check in sunlight
and near a lamp: empty hands, one gun, two guns, a long gun held by its foregrip
alone with a pistol in the other hand, held grenades and knife, holstered weapons,
level changes and checkpoint loads.
