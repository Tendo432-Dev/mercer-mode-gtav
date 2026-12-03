/*
 * crime.hpp
 * -----------------------------------------------------------------------------
 * GTA's wanted level for what Mercer does to GTA's people. His blows reach them as damage with no attacker
 * (APPLY_DAMAGE_TO_PED, SET_ENTITY_HEALTH), so GTA's crime system never saw him attack anyone: the police
 * only came for the officers Prototype's soldiers made hostile (the human, 11-29: "make it so mercer can get
 * wanted for attacking people"). Every place that hurts, grabs or kills a GTA person says so here; this
 * reports the crime to GTA (REPORT_CRIME) and raises the wanted level the way GTA would for it.
 * While he is disguised GTA's max wanted level is 0 (MercerController::policeSearch), so nothing is raised then:
 * whether he is noticed is Prototype's soldiers' to say.
 * -----------------------------------------------------------------------------
 */
#pragma once

namespace bridge::crime {

// Mercer hurt (or grabbed) `ped`; `killed` when they died of it.
void attacked(int ped, bool killed);

}  // namespace bridge::crime
