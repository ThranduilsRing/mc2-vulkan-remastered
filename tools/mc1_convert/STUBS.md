# MC1 roadmap stub index

These interfaces are uncalled placeholders. All new operation bodies raise
`NotImplementedError("MC1-xx")`; dataclasses only hold caller-supplied data.
No stub validates, converts, generates ABL, hashes, or writes content yet.
Paths below are relative to `tools/mc1_convert`.

| Roadmap ID | File::symbol |
| --- | --- |
| MC1-01 | `manifest.py::ConversionManifest`, `hash_inputs`, `hash_outputs` |
| MC1-02 | `assets.py::AssetRequirement`, `collect_requirements`, `validate_requirements` |
| MC1-03 | `assets.py::ResolvedType` |
| MC1-04 | `identity.py::ActorBinding`, `IdentityLayout`, `IdentityMap`, `build_identity_map` |
| MC1-05 | `parts.py::validate_groups` |
| MC1-06 | `abl_rewrite.py::emit_identity_helpers` (future ABL `mc1GetVehicleID`) |
| MC1-07 | `abl_rewrite.py::emit_source_type_helpers` (future ABL `mc1SourceType`, `mc1NumVehicleType`) |
| MC1-08 | `identity.py::force_members`, `group_members` |
| MC1-09 | `abl_rewrite.py::emit_spatial_helpers` (future ABL `mc1InArea`, `mc1InHotSpot`) |
| MC1-10 | Deferred: changing `mission_src.py::Mc1Mission` and deadline parsing/emission would modify existing behavior. |
| MC1-11 | `objectives.py::ObjectivePolicy`, `classify_objective` |
| MC1-12 | `placement.py::validate_required_anchors` |
| MC1-13 | `emit.py::ConversionBundle`, `plan_mission`, `validate_bundle`, `write_bundle`; existing `__main__.py::main` remains unchanged. |
| MC1-14 | Engine integration proof only; outside this stub-only scope. |
| MC1-15 | Gameplay objective proof only; outside this stub-only scope. |
| MC1-16 | Save/load proof only; outside this stub-only scope. |
| MC1-17 | `manifest.py::CompatibilityIssue` (also exposed by `abl_rewrite.py`), `abl_rewrite.py::audit_calls` |
| MC1-18 | `water.py::WaterDiagnostics`, `validate_water_plan` |
| MC1-19 | `terrain_materials.py::TerrainMaterialPlan`, `classify_vertices` |
| MC1-20 | `move.py::TraversalIssue`, `audit_routes` |
| MC1-21 | `water.py::WaterBody`, `partition_water_bodies` |
| MC1-22 | `campaign.py::CampaignPlan`, `build_campaign_plan`; live `CAMPAIGNS` remains unchanged. |
| MC1-23 | `briefing.py::briefing_fields`; no emitter integration. |
| MC1-24 | `campaign.py::campaign_blocks` |
| MC1-25 | `logistics.py::PurchaseInventory`, `read_purchase`, `purchase_blocks` |
| MC1-26 | `logistics.py::SalvageGrant`, `SalvagePolicy`, `collect_salvage_calls` |
| MC1-27 | `pilots.py::PilotSpec`, `PilotMapping`, `read_pilot`, `pilot_blocks` |
| MC1-28 | `trains.py::TrainSpec`, `TrainProxyPlan`, `read_trains`, `plan_train_proxy` |
| MC1-29 | `media.py::MediaRef`, `MediaMap`, `collect_media_refs`, `rewrite_media_calls` |
| MC1-30 | `standin_pick.py::range_distance`, `role_distance`; selection/reporting remains unchanged. |
| MC1-31 | Release proof and gates only; outside this stub-only scope. |

Existing function/class definitions, tables, export lists, entry points and ABL
helper strings are unchanged. The new helper emitters are Python placeholders,
not generated ABL implementations. Source actor identity remains separate from
`assets.py::ResolvedType`; no stand-in is selected or installed by these stubs.
