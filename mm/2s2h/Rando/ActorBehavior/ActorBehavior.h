#ifndef RANDO_ACTOR_BEHAVIOR_H
#define RANDO_ACTOR_BEHAVIOR_H

#include "Rando/Rando.h"

struct ObjGrass;
struct ObjGrassElement;

namespace Rando {

namespace ActorBehavior {

void Init();
void OnFileLoad();

RandoCheckId GetObjectRandoCheckId(void* actor);
void SetObjectRandoCheckId(const void* object, RandoCheckId rc);

// Type-based CSMC grass draws (ObjGrass.cpp), shared with the OoTMM fallback so grass known
// only by the xflag identity still renders its CSMC color; RITYPE_MAX = vanilla-look rando bush.
Gfx* GetObjGrassDListForType(RandoItemType randoItemType);
Gfx* GetObjGrassXluDListForType(RandoItemType randoItemType);
void EnKusaBushRandoDrawForType(Actor* actor, PlayState* play, RandoItemType randoItemType);
void ObjGrassRandoDrawOpaForType(::ObjGrass* objGrass, ::ObjGrassElement* grassElem, s32 j,
                                 RandoItemType randoItemType);
void ObjGrassRandoDrawXluForType(::ObjGrass* objGrass, ::ObjGrassElement* grassElem, RandoItemType randoItemType);

// Type-based CSMC pot draw (ObjTsubo.cpp), shared with the OoTMM fallback so pots known only
// by the xflag identity still render their CSMC texture.
void ObjTsuboRandoDrawForType(Actor* actor, PlayState* play, RandoItemType randoItemType);

void InitDmChar01Behavior();
void InitDmChar05Behavior();
void InitDmChar08Behavior();
void InitDmHinaBehavior();
void InitDmStkBehavior();
void InitDoorWarp1VBehavior();
void InitEnAkindonutsBehavior();
void InitEnAlBehavior();
void InitEnAnBehavior();
void InitEnAob01Behavior();
void InitEnAzBehavior();
void InitEnBabaBehavior();
void InitEnBalBehavior();
void InitEnBjtBehavior();
void InitEnBomBowlManBehavior();
void InitEnBoxBehavior();
void InitEnCowBehavior();
void InitEnDaiBehavior();
void InitEnDnhBehavior();
void InitEnElfgrpBehavior();
void InitEnElforgBehavior();
void InitEnFish2Behavior();
void InitEnemyDropBehavior();
void InitEnFsnBehavior();
void InitEnFuBehavior();
void InitEnGamelupyBehavior();
void InitEnGb2Behavior();
void InitEnGegBehavior();
void InitEnGgBehavior();
void InitEnGinkoBehavior();
void InitEnGirlABehavior();
void InitEnGKBehavior();
void InitEnGoBehavior();
void InitEnGsBehavior();
void InitEnHgBehavior();
void InitEnInBehavior();
void InitEnInvadepohBehavior();
void InitEnItem00Behavior();
void InitEnJgameTsnBehavior();
void InitEnJgBehavior();
void InitEnJsBehavior();
void InitEnKgyBehavior();
void InitEnKitanBehavior();
void InitEnKnightBehavior();
void InitEnKujiyaBehavior();
void InitEnLiftNutsBehavior();
void InitEnMa4Behavior();
void InitEnMaYtoBehavior();
void InitEnMinifrogBehavior();
void InitEnMnkBehavior();
void InitEnNbBehavior();
void InitEnOsnBehavior();
void InitEnOtBehavior();
void InitEnOwlBehavior();
void InitEnPmBehavior();
void InitEnRuppecrowBehavior();
void InitEnRzBehavior();
void InitEnScopenutsBehavior();
void InitEnSellnutsBehavior();
void InitEnShnBehavior();
void InitEnSiBehavior();
void InitEnSob1Behavior();
void InitEnSshBehavior();
void InitEnStoneheishiBehavior();
void InitEnSyatekiManBehavior();
void InitEnTabBehavior();
void InitEnTakarayaBehavior();
void InitEnTalkBehavior();
void InitEnTimeTagBehavior();
void InitEnTotoBehavior();
void InitEnTrtBehavior();
void InitEnYbBehavior();
void InitEnZogBehavior();
void InitEnZotBehavior();
void InitEnZowBehavior();
void InitItemBHeartBehavior();
void InitItemGetBehavior();
void InitObjKibakoBehavior();
void InitObjGrassBehavior();
void InitObjMoonStoneBehavior();
void InitObjSnowballBehavior();
void InitObjTaruBehavior();
void InitObjTreeBehavior();
void InitObjTsuboBehavior();
void InitObjWarpstoneBehavior();
void InitPlayerBehavior();
void InitSoulsBehavior();
void InitTrapsBehavior();

} // namespace ActorBehavior

} // namespace Rando

#endif
