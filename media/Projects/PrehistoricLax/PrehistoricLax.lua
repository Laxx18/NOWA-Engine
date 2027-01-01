module("PrehistoricLax", package.seeall);
-- Scene: Level1

require("init");

-- File scope locals are fine here: the state tables below live in the SAME chunk, so they
-- close over these as upvalues. What does NOT work is declaring them inside connect() - the
-- state functions cannot see those, which is the trap the old PrehistoricLax_0 script ran
-- into ("variables created in connect are out of scope in WalkState execute").
local prehistoricLax = nil;
local cameraComponent = nil;
local followCamera2DComponent = nil;
local areaOfInterestComponent = nil;
local mainGameObject = nil;
local playerController = nil;
local animationBlender = nil;
local moneySound = nil;
local hurtSound = nil;
-- The death cry (SimpleSoundComponent "Die", Die.wav). Without it the hurt sound with a deeper pitch.
local dieSound = nil;
-- Player attributes (main game object, saved) and the status bar texts that show them.
local energy = nil;
local strength = nil;
local experience = nil;
local ascension = nil;
local level = nil;
local coins = nil;
local killedEnemies = nil;
local energyProgress = nil;
-- Damage trail of the energy bar: a second progress bar (skin ProgressValueBarTrail) right under
-- 'EnergyProgress' (skin ProgressValueBarOverlay). It holds the old value for a moment after a hit and
-- then shrinks, like the enemy energy bars.
local energyTrailProgress = nil;
local energyPercent = 0;
local energyTrailPercent = 0;
local energyTrailDelay = 0;
-- The energy as a number in the middle of the energy bar ("75 / 120"), see setEnergy.
local energyValueText = nil;
-- Energy items that were taken but are only hidden until their sound has played, keyed by game object id. So walking
-- into the hidden item again does not take it twice.
local takenEnergyItems = {};
local strengthText = nil;
local levelText = nil;
local experienceText = nil;
local coinsText = nil;
local killedEnemiesText = nil;
local hitParticle = nil;

-- Wind streaks behind the player, only with the speed shoes (setUseAcceleration) and only at full speed.
-- The ParticleFxComponent "SpeedWind" on the player uses the particle system SpeedWind (Particles.particle2).
-- Attention: one table instead of single locals. Lua allows only 60 upvalues per function, and connect is
-- already close to that limit.
local SpeedWind =
{
    particle = nil,
    isActive = false,
    -- Set by reactOnAccelerationChanged: the speed ramp has reached the top speed.
    isAtTopSpeed = false,
    -- The ramp counts as through at this share of the top speed.
    RAMP_FACTOR = 0.98,
    -- The wind needs real movement as well: the ramp is not reset when the player just stops, and standing in
    -- front of a wall must not blow. Above this share of the max speed the wind starts, below the lower one it
    -- stops again (the gap keeps it from flickering on small speed changes).
    START_FACTOR = 0.8,
    STOP_FACTOR = 0.6
};

-- Saving with 'Use' at a save point (performAction "save"). The save itself waits a moment after the sound and the
-- particles are started, so they are already running when writing the file holds the game for a moment.
local SaveRequest =
{
    savepoint = nil,
    timer = 0,
    -- No second save right after the first one, e.g. from pressing 'Use' twice.
    cooldown = 0,
    DELAY = 0.25,
    COOLDOWN = 3.0
};

-- Leaving the ui mode with a verb confirmed by the gamepad A button: A is the jump button too and is still down in this frame.
-- As soon as the movement lock is gone, the walking state jumps. Pickup, lever, read and talk switch into an own state, there A
-- does nothing - 'save' and 'unlock' stay in the walking state. Then the lock stays until A is released, see leaveUiModeAfterJumpRelease.
local UiRelease =
{
    waitForJumpRelease = false
};

-- Reading a stone plate ('Read', performAction "readPlate"): the player turns towards the plate and reads it out loud
-- in his speech bubble, see ReadState. One table, because of the upvalue limit of connect.
local Reading =
{
    plate = nil,
    -- Seconds until the player turns back: as long as all lines of the plate are up in the speech bubble.
    duration = 0,
    timer = 0,
    targetOrientation = nil,
    -- Only the action key (gamepad B, back) ends the reading earlier, walking and jumping are locked meanwhile. Only a NEW
    -- press counts, a press that is still down when the reading starts does not.
    keysWereDown = false,
    -- How hard the body is turned towards the plate (applyOmegaForceRotateTo), the engine caps the speed itself.
    TURN_STRENGTH = 10.0,
    -- A plate this close to the walking line (z) is not "behind" the player, he then only turns left or right.
    MIN_DEPTH = 0.2
};

-- Talking to an NPC ('Talk', performAction "talkToNpc"): the player stands still while the NPC talks, see TalkState.
local Talking =
{
    -- Seconds the player is held: as long as the captions of the NPC are up, an NPC script can extend it, see holdTalk.
    duration = 0,
    timer = 0,
    -- See Reading.keysWereDown
    keysWereDown = false,
    -- The speech bubble moves on to the next caption a frame later and fires reactOnSpeechDone after the last one. Without
    -- this little extra the state could be over just before, then an NPC script could not extend it anymore (holdTalk).
    END_GRACE = 0.5,
    -- The player stays while the bubble of the NPC is up (TalkState). An NPC without reactOnSpeechDone never switches its bubble off,
    -- so at most these seconds longer than the computed time.
    MAX_OVERRUN = 8.0,
    -- Id of the NPC, that talks right now (startNpcTalk). The player keeps quiet meanwhile, see isNpcTalking.
    npcId = nil,
    -- Id of the NPC of this talk for the skip with B. Not cleared by isNpcTalking (npcId is, as soon as the bubble is off), only at the end
    -- of the TalkState, so the skip always reaches the NPC.
    talkNpcId = nil,
    -- The orientation that looks at the NPC (like reading a plate, see getReadTargetOrientation), set in TalkState enter.
    targetOrientation = nil
};

-- The play time top left (MyGUITextComponent "PlayTime" in global.scene), see updatePlayTime. Only written when the shown second changes.
local PlayTimeHud =
{
    text = nil,
    shownSeconds = -1
};

-- The walked distance of the run (attribute WalkedDistance), see updateWalkedDistance.
local WalkedDistance =
{
    -- Feet position of the last frame, nil after connect (scene change, respawn, loaded save game).
    lastPosition = nil
};
-- A jump of the position larger than this in one frame is no walking: a teleporter, a respawn, an exit, a save game. Not counted.
WALKED_DISTANCE_MAX_STEP = 2.0;
-- Below this per frame it is only the physics settling (standing still), not counted.
WALKED_DISTANCE_MIN_STEP = 0.002;

-- The feet tilt with the ground (ramps, slopes), on top of the walk animation. The engine does the bone work
-- (AnimationBlender:setFootSlopeAlignment), this script only tells it every frame what the ground looks like.
-- One table again, because of the upvalue limit of connect.
local FootSlope =
{
    LEFT_FOOT_BONE = "Boy 1 L Foot",
    RIGHT_FOOT_BONE = "Boy 1 R Foot",
    -- How far the ankle bends either way, in degrees. Steeper ground is only followed up to this angle.
    MAX_ANGLE = 25,
    -- Seconds the tilt takes to follow a new slope, a jump or a landing.
    BLEND_TIME = 0.12,
    -- Above this height over the ground the player counts as in the air and the feet go back to the plain
    -- animation. Same value WalkingStateJumpNRun uses for 'inAir'.
    AIR_HEIGHT = 0.4
};
-- The full exploration map and its cursor, see MapState. One table, because of the upvalue limit of connect.
local MapView =
{
    explorationMap = nil,
    open = false,
    -- Keys down in the last frame and keys pressed in this frame, see readMapPresses.
    wasDown = {},
    presses = {},
    mapWasDown = false,
    -- Left stick / arrow keys: the first step at once, the next after MOVE_DELAY, then every MOVE_REPEAT seconds.
    moving = false,
    moveTimer = 0,
    MOVE_DELAY = 0.35,
    MOVE_REPEAT = 0.12,
    -- Top right on the full map.
    HINT = "D-Pad: Level   Stick: Field   A: Marker   Y: Remove   LT/RT: Zoom   B: Back",
    -- Top right while the marker editor is open, see updateMapHint.
    EDIT_HINT = "D-Pad / Stick: Choose Text   A: OK   Y: Remove   B: Cancel   Keyboard: Type",
    hintEditing = false
};

-- Carrying and throwing objects (the crates), see CARRY in init.lua and the carry functions at the end. The logic and its state
-- live in PlayerCarry.lua, this script only forwards to it.
local PlayerCarry = require("PlayerCarry");

-- The playable piano (Level27, next to the shack), see PIANO in init.lua and PianoState. The logic lives in PlayerPiano.lua.
local PlayerPiano = require("PlayerPiano");

-- The pyramid with the sun wheel and the laser (LevelX1 for now), see PYRAMID_PUZZLES in init.lua and DialState. The logic lives in
-- PyramidPuzzle.lua. Only the small functions below the DialState use it (upvalue limit of connect / update / performAction).
local PyramidPuzzle = require("PyramidPuzzle");

-- The lever puzzles (Level25: winch and bridge), see LEVER_PUZZLES in init.lua. The logic lives in LeverPuzzle.lua. Only the small
-- functions below the LeverState use it (upvalue limit of connect / update / performAction).
local LeverPuzzle = require("LeverPuzzle");
-- Levers that turn the conveyors around (name ConveyorLever*, belts TagName ConveyorMechanics), see CONVEYOR_LEVER in init.lua. They behave like puzzle levers.
local ConveyorLever = require("ConveyorLever");

-- The teleporters ("Stargate", Level7 / Level17 ...), see TELEPORTERS in init.lua and TeleportState. The logic lives in PlayerTeleport.lua.
local PlayerTeleport = require("PlayerTeleport");

-- Buying in a shop (Emma in Level38), see SHOP_EMMA in init.lua and ShopState. The logic lives in PlayerShop.lua.
local PlayerShop = require("PlayerShop");

-- The bombs (bought in Emma's shop), see BOMB in init.lua and the bomb functions at the end. The logic lives in PlayerBomb.lua.
local PlayerBomb = require("PlayerBomb");

-- The weapons (club, sword ...), see WEAPONS in init.lua, SpinState and the weapon functions at the end. The logic lives in PlayerWeapons.lua.
local PlayerWeapons = require("PlayerWeapons");

-- The slide shoes (ABILITY_CAN_SLIDE): sliding Lax mows enemies down, see SLIDE_SHOES in init.lua. The logic lives in SlideShoes.lua.
-- Attention: no local here (upvalue limit of connect / update), the module is the global table SlideShoes.
require("SlideShoes");

-- The code lock of a treasure chest (VirtualNumpadComponent), see startCodeLock and NumpadState.
local CodeLock =
{
    chest = nil,
    numpad = nil,
    sceneName = "",
    WRONG_LINES = { "No. The wheels click back to zero.", "Wrong. That was not it.", "Hm. Not these three numbers." },
    OPEN_LINES = { "Click... click... click. It opens!", "There is something in there." },
    CANCEL_LINE = "Maybe later. When I remember the numbers."
};

-- Click2Point: the verb buttons, the inventory and the speech bubble of the player.
local speechBubbleComponent = nil;
local inventoryComponent = nil;
local inputDeviceComponent = nil;
local padFocusComponent = nil;
local verbButtons = {};
-- Collected once per scene, see collectPointsOfInterest. Holds the casted game objects, NOT ids:
-- the only one that ever disappears is an item the player takes, and that rebuilds the list.
local pointsOfInterest = {};
-- What the player is standing in front of right now, or nil.
local currentPointOfInterest = nil;
-- The inventory item the player picked for 'Use', or an empty string.
local selectedResourceName = "";
-- Gamepad navigation of the status bar. While it runs the player does not move, because the focus
-- uses the same UP / DOWN / LEFT / RIGHT actions.
local isUiModeActive = false;
local uiKeyWasDown = false;

local playerDeadListenerId = nil;
local enemyDeadListenerId = nil;
local enemyNearPlayerListenerId = nil;
local enemyVulnerableListenerId = nil;
local bossStrikeListenerId = nil;
-- Enemy balance (2026-12-07): the listener of the EnemyHitEvent (poise, anti-air, hit-stop) and the poise of every enemy that was hit,
-- keyed by the enemy's id. One table, the main chunk is close to the limit of locals.
-- attackCounts: the attacks of every enemy so far (feintEvery).
local enemyBalance = { hitListenerId = nil, poise = {}, attackCounts = {} };

-- Mirrors NOWA::Direction from PlayerControllerComponents.h.
-- Attention: this order is NOT the one the old script used - RIGHT comes before LEFT here.
local DIR_NONE, DIR_RIGHT, DIR_LEFT, DIR_UP, DIR_DOWN = 0, 1, 2, 3, 4;

-- Which way the player is facing, kept up to date by reactOnDirectionChanged, so a state can
-- hold the facing or throw the ragdoll in the right direction without looking at the input.
local facingDirection = DIR_RIGHT;

-- Counted up on every swing and sent along with the PlayerAttackEvent. The cudgel script uses
-- it to make sure ONE swing can only ever cost an enemy energy ONCE, no matter how many
-- frames the kinematic contact keeps firing.
local attackId = 0;

-- True while the player lies in the ragdoll. The short invulnerability after a hit (i-frames) is
-- tracked separately in invulnerableTimer, so the two can never switch each other off.
local isInvulnerable = false;

-- True from the moment the run is over. The disconnect that follows the scene change must NOT push the
-- values of the dead player into the global values anymore, otherwise a new run would start with them.
local isRespawning = false;

---------------------------------------------------------------------------------------------------
-- Attack
--
-- The swing is NOT a state and not a child state any more. It is an OVERLAY animation that is
-- layered on top of whatever the walking state is playing, plus a timer that lives right here.
--
-- Why the overlay and not a state:
--
--   A state - child state or not - owns the animation. While it ran, the walking state was not
--   allowed to blend, so the player kept the punch pose while the physics carried on moving him:
--   he was sliding across the floor in a punch. Layering solves exactly that. The walking state
--   keeps doing its job - input, velocity, facing, the locomotion clip and addTime() - and the
--   punch is added on top of it. That is the "oben schlagen, unten laufen" case.
--
--   The overlay also does not go through AnimationBlenderV2::internalBlend(), which refuses every
--   new blend while a non looping clip is still running. That guard is what made the second press
--   do nothing for a second or two. An overlay has no such gate.
--
-- The timer is driven from PrehistoricLax["update"], which the LuaScriptComponent calls every frame.
---------------------------------------------------------------------------------------------------

-- Which bone chain the swing owns. That bone and ALL of its children are driven by the punch,
-- everything below it keeps walking.
--
--     Boy 1 Pelvis
--       Boy 1 Spine  ->  Spine1 -> Spine2 -> Neck/Head, clavicles, arms, hands, hoodie, backpack
--       Boy 1 L Thigh -> L Calf -> L Foot -> L Toe0
--       Boy 1 R Thigh -> R Calf -> R Foot -> R Toe0
--
-- The pelvis itself stays with the walk animation, which keeps the hip movement of the walk cycle
-- intact while the arms swing.
local ATTACK_OVERLAY_BONE = "Boy 1 Spine";

-- Prints the overlay bone hierarchy and one line per frame while the swing runs.
local ATTACK_DEBUG = false;

-- ATTACK_CHAIN_INFLUENCE: how much of the spine chain the punch owns (1.0 = walk has no say above
-- the pelvis). ATTACK_BODY_INFLUENCE: how far the punch reaches into pelvis and legs; 0.25 to 0.35
-- lets the whole body lean into the swing. Above 0.4 the root motion of the clip starts to pull the
-- character backwards.
local ATTACK_CHAIN_INFLUENCE = 1.0;
local ATTACK_BODY_INFLUENCE = 0.3;

-- Playback speed of the punch. NOT the player controller's animation speed, which follows the
-- walking speed and made a 0.87 second punch take two to three seconds.
local ATTACK_SPEED = 1.0;

-- Fade in / out of the overlay. Short, but not zero - a hard cut makes the arm jump.
local ATTACK_BLEND_IN = 0.08;

-- The part of the swing that actually hurts, as a fraction of the punch clip. This is the ONE
-- damage window: the trade rule against enemy attacks AND the PlayerAttackEvent the cudgel script
-- listens to both read it, so the two can never disagree about when the swing is dangerous.
local ATTACK_HIT_START = 0.35;
local ATTACK_HIT_END = 0.75;

-- Pure safety net. The swing ends on the clip, not on this.
local ATTACK_TIMEOUT = 2.0;

local isAttacking = false;
local attackTime = 0;

-- True while the swing is the heavy blow of the black belt ("Boy 1 Punch 2", second attack key) instead of the punch.
-- It has its own speed and damage window, and sends more damage and knockback to the cudgel (see init.lua).
local isHeavyAttack = false;
-- The directional swings (DIRECTIONAL_SWING in init.lua): direction of the current swing ("up", "down", nil = the normal swing to the front),
-- whether PrehistoricLaxBoy.skeleton has the clips, and the swing that already bounced the player off an enemy (down swing).
DirectionalSwing = { direction = nil, hasUp = false, hasDown = false, bouncedAttackId = -1 };
-- The use key (gamepad LB / Steam Deck L1, keyboard U), read on its rising edge in updateUseKey.
local useKeyWasDown = false;
-- The camera key (gamepad R3, keyboard V), see updateCameraModeKey: a short press switches the detail camera (closer to Lax, e.g. for
-- trailer videos) on / off, holding it switches 3D / 2D. keyWasDown / downTime / holdDone: the state of the key, bossListenerId: the
-- BossFightStartEvent listener that switches the detail camera off for the fight.
DetailCamera = { keyWasDown = false, downTime = 0, holdDone = false, bossListenerId = nil };

-- True while the swing is inside its damage window. This used to be the whole lifetime of the
-- overlay, which is where the long echo came from: the overlay stays active until the clip is
-- finished AND faded out, so PlayerAttackEvent kept isActive true long after the weapon had
-- visibly come to rest. The attackId only stops the SAME enemy from being hurt twice per swing,
-- so a second enemy walking into that tail still got hit. The window below is what the cudgel
-- sees now.
local attackHitActive = false;

---------------------------------------------------------------------------------------------------
-- Enemy combat
--
--   1. Telegraph. An enemy starts ITS attack (ANIM_ATTACK_1) as soon as the player comes within
--      its attackReach (EnemyNearPlayerEvent from the enemy's script) or touches it. The damage
--      lands at the impact moment of that attack (attackImpactDelay), and only if the player is
--      still within reach. A player who jumps or steps away in time dodges.
--   2. Trade rule. If the player's own swing is in its active window and he faces the enemy, the
--      enemy's attack is not started resp. does not land (at impact).
--   3. Hit reaction. Energy loss, sound, particle and the KnockbackState, which throws the player
--      away from the enemy. Getting hit cancels the own swing.
--   4. I-frames. PLAYER_IFRAME_TIME seconds of invulnerability with blinking after a hit.
--   5. Pressure. The enemy attacks again after its cooldown while the player stays in reach
--      (its script keeps sending EnemyNearPlayerEvent).
--   6. Counter. Some enemies (crocodile, gorilla) strike back right after a hit: their script sends
--      EnemyNearPlayerEvent with counter = true. A counter ignores the trade rule and the cooldown,
--      so swinging on and on does not protect the player. Hit, then step away.
--
-- All values per enemy type live in EnemyProfiles (init.lua), keyed by the enemy's tag name.
---------------------------------------------------------------------------------------------------
local invulnerableTimer = 0;
local blinkTimer = 0;
local playerBlinkVisible = true;

-- Throttle for the danger contact shake. onPlayerDangerContact fires every frame of contact, and
-- a shake per frame is not a shake - the trauma never gets a chance to decay, so it pins at full
-- strength and reads as a permanent rumble instead of as standing in something that hurts.
local dangerShakeTimer = 0;

-- Continuous danger damage (spikes, lava). Newton only calls onPlayerDangerContact when it RECALCULATES the
-- contact. A player who stands still keeps a valid contact cache (ndScene::ValidateContactCache), so the
-- callback stops although he still stands in the spikes. Therefore the callback only marks the contact, and
-- the damage is applied per second in update: as long as new callbacks arrive, or the player has not moved
-- since the last one (then the cached contact is still the same contact).
local DANGER_DAMAGE_PER_SECOND = 24;   -- formerly 0.2 per callback, i.e. 24 per second at 120 Hz with one contact point
local DANGER_CONTACT_GRACE = 0.1;      -- seconds without a callback, after which a MOVED player is out of the danger
local DANGER_STILL_TOLERANCE = 0.02;   -- movement since the last callback, that still counts as standing still
local dangerContactActive = false;
local dangerContactTimer = 0;
local dangerContactPosition = nil;

-- Set by hitPlayer, used by the KnockbackState.
local knockbackVelocityX = 0;
local knockbackVelocityUp = 0;
local knockbackTime = 0;

-- Per enemy attack state, keyed by the enemy's game object id. Entries are dropped on the enemy's
-- EnemyDeadEvent, long before its delayed delete - so every id in here refers to a live enemy.
local enemyCombat = {};

-- Enemies killed but not deleted yet, keyed by game object id (from EnemyDeadEvent).
local deadEnemies = {};

-- Enemies that have made themselves defenceless on purpose, keyed by game object id (from
-- EnemyVulnerableEvent). The pterodactyl sets this while it hovers after an attack: without it the
-- player could never land a hit on it, because touching the boss would start the boss's own
-- contact attack in the same moment.
local passiveEnemies = {};

---------------------------------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------------------------------

function getEnergy()
    return energy:getValueNumber();
end

function getLevel()
    return level:getValueNumber();
end

-- Clamped to the max energy of the current level. The progress bar has a range of 100, so it
-- shows the percentage.
function setEnergy(value)
    local maxEnergy = getMaxEnergy(getLevel());
    if (value > maxEnergy) then
        value = maxEnergy;
    end
    energy:setValueNumber(value);

    local oldEnergyPercent = energyPercent;
    energyPercent = math.floor(value * 100 / maxEnergy + 0.5);
    energyProgress:setValue(energyPercent);

    -- Rounded up: with 0.4 energy left the player is still alive, so the bar must not say 0.
    if (nil ~= energyValueText) then
        energyValueText:setCaption(toString(math.ceil(value)) .. " / " .. toString(maxEnergy));
    end

    if (energyPercent < energyTrailPercent) then
        -- Damage: the trail stays for a moment, see updateEnergyTrail.
        -- Attention: only when the trail had caught up, i.e. at the START of the damage. Continuous damage (thorns, lava) calls this
        -- every frame, and resetting the delay every frame held the trail at the old value until the contact was over.
        if (energyTrailPercent <= oldEnergyPercent) then
            energyTrailDelay = HUD_ENERGY_TRAIL_DELAY;
        end
    else
        -- Heal: the trail simply follows.
        energyTrailPercent = energyPercent;
        energyTrailProgress:setValue(energyTrailPercent);
    end
end

-- One level up, whatever the experience is (the lightning bolt, Emma's song on the piano): exactly the experience missing for the next
-- level is added, so the level up (strength, full energy, sound, camera, status bar) is the normal one of addExperience.
function grantLevelUp()
    local missingExperience = ascension:getValueNumber() - experience:getValueNumber();
    if (missingExperience > 0) then
        addExperience(missingExperience);
    end
end

-- Meat (TagName Energy), life (TagName MaxEnergyPlus), the lightning bolt (TagName LevelUp) and the gold sack (TagName GoldSack, Level36),
-- all taken with 'Take'. All are gone for good
-- (setItemTaken, applyWorldState). The item is hidden at once and deleted only after ITEM_SOUND_DELETE_DELAY, so its own
-- SimpleSoundComponent, if it has one, can play to the end.
function takeEnergyItem(item)
    local itemId = item:getId();
    if (true == takenEnergyItems[itemId]) then
        do return end;
    end
    takenEnergyItems[itemId] = true;

    local tagName = item:getTagName();
    if ("MaxEnergyPlus" == tagName) then
        addMaxEnergyBonus(MAX_ENERGY_PLUS_AMOUNT);
        -- The new energy is there at once, not only an empty piece of the bar.
        setEnergy(getEnergy() + MAX_ENERGY_PLUS_AMOUNT);
        log("[PrehistoricLax] Max energy +" .. toString(MAX_ENERGY_PLUS_AMOUNT) .. " -> " .. toString(getMaxEnergy(getLevel())));
    elseif ("LevelUp" == tagName) then
        grantLevelUp();
        log("[PrehistoricLax] Lightning bolt -> level: " .. getLevel());
    elseif ("Buddha" == tagName) then
        -- The golden Buddha (Level27): Lax becomes a monk. The ability (ABILITY_MONK) is set by setItemTaken below (ITEM_ABILITIES).
        log("[PrehistoricLax] Buddha -> monk");
        -- Attention: formerly missing. Taken with 'Take' like the meat, so it has no InventoryItemComponent and never came into the
        -- inventory. Now it lies there like the shoes or the amulet, remembered for the next scene (restoreInventory in init.lua).
        rememberInventoryItem(MONK.inventoryResource, 1);
        inventoryComponent:addQuantity(MONK.inventoryResource, 1);
    elseif ("Mindfulness" == tagName) then
        -- A scroll of mindfulness: MONK.scrollBonus more healing per level from now on. Its flag (setItemTaken below) is what counts,
        -- see getMonkHealBudget in init.lua. No energy now. In the inventory it only shows what it does (the description).
        log("[PrehistoricLax] Mindfulness scroll -> monk heal budget " .. toString(getMonkHealBudget() + MONK.scrollBonus));
        rememberInventoryItem(MONK.scrollResource, 1);
        inventoryComponent:addQuantity(MONK.scrollResource, 1);
    elseif ("MindfulnessBlue" == tagName) then
        -- The blue scroll: the used up inner peace flows back in the same level after MONK.refillTime, see updateMonkRefill. Its flag
        -- (setItemTaken below) is what counts, see hasMonkRefill in init.lua.
        log("[PrehistoricLax] Blue mindfulness scroll -> monk refill after " .. toString(MONK.refillTime) .. " s");
        rememberInventoryItem(MONK.blueScrollResource, 1);
        inventoryComponent:addQuantity(MONK.blueScrollResource, 1);
    elseif ("GoldSack" == tagName) then
        -- A sack full of gold (Level36): GOLD_SACK_COINS coins at once, no energy. The coins attribute is what counts (saved with the
        -- player attributes), the inventory only shows it; restoreInventory in init.lua brings both together after a scene change.
        coins:setValueNumber(coins:getValueNumber() + GOLD_SACK_COINS);
        inventoryComponent:addQuantity("CoinItem", GOLD_SACK_COINS);
        -- Every coin ever collected, see ACHIEVEMENTS in init.lua.
        addAchievementStat("CoinsCollectedTotal", GOLD_SACK_COINS);
        updateHud();
        log("[PrehistoricLax] Gold sack -> coins +" .. toString(GOLD_SACK_COINS) .. " -> " .. toString(coins:getValueNumber()));
    else
        setEnergy(getMaxEnergy(getLevel()));
    end

    local itemSound = item:getSimpleSoundComponent();
    if (nil ~= itemSound) then
        itemSound:setActivated(true);
    elseif ("Buddha" == tagName or "Mindfulness" == tagName or "MindfulnessBlue" == tagName) then
        -- Magic4.wav and the glitter instead of the munching of the meat.
        playPlayerMagic(true);
    elseif ("GoldSack" == tagName) then
        -- The jingle of the coins instead of the munching of the meat.
        moneySound:setActivated(true);
    else
        prehistoricLax:getSimpleSoundComponentFromName("Energy"):setActivated(true);
    end
    if ("Buddha" == tagName) then
        sayLines(MONK.takenLines);
    elseif ("Mindfulness" == tagName) then
        sayLines(MONK.scrollTakenLines);
    elseif ("MindfulnessBlue" == tagName) then
        sayLines(MONK.blueScrollTakenLines);
    end

    local speech = ENERGY_ITEM_SPEECHES[tagName];
    if (nil ~= speech) then
        say(speech);
    end

    setItemTaken(item);
    item:setVisible(false);
    AppStateManager:getGameObjectController():deleteDelayedGameObject(itemId, ITEM_SOUND_DELETE_DELAY);
end

function updateEnergyTrail(dt)
    if (energyTrailPercent <= energyPercent) then
        do return end;
    end

    if (energyTrailDelay > 0) then
        energyTrailDelay = energyTrailDelay - dt;
        do return end;
    end

    energyTrailPercent = energyTrailPercent - HUD_ENERGY_TRAIL_SPEED * dt;
    if (energyTrailPercent < energyPercent) then
        energyTrailPercent = energyPercent;
    end
    energyTrailProgress:setValue(math.floor(energyTrailPercent + 0.5));
end

-- Writes all attributes into the status bar.
function updateHud()
    -- tr: the label in the language of the player (Translations/<Language>.txt), the number is added afterwards
    strengthText:setCaption(tr("Strength:") .. " " .. strength:getValueNumber());
    levelText:setCaption(tr("Level:") .. " " .. getLevel());
    experienceText:setCaption(tr("Experience:") .. " " .. experience:getValueNumber() .. " / " .. ascension:getValueNumber());
    coinsText:setCaption(tr("Coins:") .. " " .. coins:getValueNumber());
    killedEnemiesText:setCaption(tr("Killed Enemies:") .. " " .. killedEnemies:getValueNumber());
    setEnergy(getEnergy());
end

-- Adds experience and levels up as often as it is enough for. Every level up gives strength and max
-- energy (see init.lua) and refills the energy. The experience counts on in total, Ascension is the total for the next level.
function addExperience(amount)
    local value = experience:getValueNumber() + amount;
    local hasLevelUp = false;

    while (value >= ascension:getValueNumber()) do
        level:setValueNumber(getLevel() + 1);
        strength:setValueNumber(strength:getValueNumber() + STRENGTH_PER_LEVEL);
        ascension:setValueNumber(getTotalExperienceForLevel(getLevel()));
        hasLevelUp = true;
        prehistoricLax:getSimpleSoundComponentFromName("LevelUp"):setActivated(true);
    end

    experience:setValueNumber(value);

    if (true == hasLevelUp) then
        setEnergy(getMaxEnergy(getLevel()));
        log("[PrehistoricLax] Level up -> level: " .. getLevel() .. " strength: " .. strength:getValueNumber() .. " max energy: " .. getMaxEnergy(getLevel()));

        -- A POSITIVE punch, so the camera breathes outwards and comes back. No shake: a level up
        -- is good news, and shake always reads as damage no matter what triggered it.
        followCamera2DComponent:punchZoom(CameraFx.levelUpPunch, CameraFx.levelUpPunchTime);
    end

    updateHud();
end

-- +1 when the player faces right, -1 when he faces left.
function getFacingSign()
    if (facingDirection == DIR_LEFT) then
        return -1;
    end
    return 1;
end

-- Central damage entry point for energy and death. The visible reaction is up to the caller.
function applyDamage(amount)
    if (true == isInvulnerable or invulnerableTimer > 0) then
        do return end;
    end

    local newEnergy = getEnergy() - amount;
    if (newEnergy < 0) then
        newEnergy = 0;
    end
    setEnergy(newEnergy);

    if (newEnergy <= 0) then
        -- requestState is queued and applied at the top of the next update, so it is safe to
        -- call from any closure.
        playerController:requestState("RagDollState");
    end
end

-- Hit by the rolling stone of a trap: all energy is gone at once, straight into the ragdoll. Also during the i-frames
-- of an enemy hit and in the knockback, only not a second time (ragdoll) and not while the run is already over.
function killPlayerByStone()
    -- The lucky star protects from everything, also from the stone.
    if (true == isInvulnerable or true == isRespawning or true == isLuckyStarActive()) then
        do return end;
    end

    stopAttack();
    invulnerableTimer = 0;
    dangerContactActive = false;
    dangerContactPosition = nil;
    setEnergy(0);
    hurtSound:setActivated(true);
    log("[PrehistoricLax] Player crushed by a stone");
    -- isInvulnerable is set in RagDollState enter: until then requestState only queues the same state again.
    playerController:requestState("RagDollState");
end

-- Swallowed whole by a big enemy (the T-Rex in Level42, TRexChase.lua): the player is gone at once, no ragdoll, no knockback, no blood,
-- like in a cartoon. Back to the save point like every death (RagDollState with RagDollState.swallowed). Also during the i-frames of an
-- enemy hit, only not with the lucky star, a second time or while the run is already over.
-- Returns true, if the player was swallowed.
function killPlayerSwallowed()
    if (true == isInvulnerable or true == isRespawning or true == isLuckyStarActive()) then
        return false;
    end

    stopAttack();
    invulnerableTimer = 0;
    dangerContactActive = false;
    dangerContactPosition = nil;
    setEnergy(0);
    RagDollState.swallowed = true;
    log("[PrehistoricLax] Player swallowed");
    -- isInvulnerable is set in RagDollState enter: until then requestState only queues the same state again.
    playerController:requestState("RagDollState");
    return true;
end
-- The scripts of the scenes are modules of their own (TRexChase.lua), see the note at _G.holdTalk.
_G.killPlayerSwallowed = killPlayerSwallowed;

-- Whether an enemy attack may hurt the player right now.
function canPlayerBeHit()
    if (true == isInvulnerable or invulnerableTimer > 0) then
        return false;
    end
    -- No hits while ragdolling or walking through a portal.
    return playerController:isInState("WalkingStateJumpNRun");
end

function setPlayerVisible(visible)
    playerBlinkVisible = visible;
    prehistoricLax:setVisible(visible);
    -- The diving goggles hang at the head bone and blink with him.
    if (true == Diving.gogglesOn and nil ~= Diving.goggles) then
        Diving.goggles:setVisible(visible);
    end
    -- The helmet too (its light stays on).
    blinkHelmetLamp(visible);
end

-- Lets a game object flash up white (HitFlashComponent on Lax). weak: a blow on armor, only a short faint flash.
function flashOnHit(gameObject, weak)
    if (nil == playerHitFlash or nil == gameObject) then
        do return end;
    end
    -- An object with a RimLightComponent (Lax) owns its datablocks: the HitFlashComponent leaves it alone, its rim flashes up white instead.
    local rimLight = gameObject:getRimLightComponent();
    if (nil ~= rimLight and true == rimLight:isActivated()) then
        local intensity = HIT_FLASH_RIM_INTENSITY or 6.0;
        if (true == weak) then
            intensity = intensity * 0.35;
        end
        rimLight:pulse(Vector3(1, 1, 1), intensity, playerHitFlash:getFlashDuration() * 2.0);
        do return end;
    end
    if (true == weak) then
        playerHitFlash:flashWithColour(gameObject, Vector3(1, 1, 1), playerHitFlash:getFlashIntensity() * 0.35, playerHitFlash:getFlashDuration() * 0.6);
    else
        playerHitFlash:flash(gameObject);
    end
end

-- The complete hit reaction of the player.
function hitPlayer(sourcePosition, profile)
    if (false == canPlayerBeHit()) then
        do return end;
    end

    -- Getting hit cancels the own swing and the meditation.
    stopAttack();
    interruptMonk();

    applyDamage(profile.strength);
    flashOnHit(prehistoricLax, false);

    local playerPosition = prehistoricLax:getPosition();

    hitParticle:setGlobalPosition(playerPosition);
    if (hitParticle:isPlaying() == false or hitParticle:isActivated() == false) then
        hitParticle:setActivated(true);
    end
    hurtSound:setActivated(true);

    -- Shake, punch zoom and hitstop in one call, scaled by how much of the energy bar the blow
    -- just took. A fixed value per hit would make a coyote nip and a boss slam feel identical,
    -- which is the one thing this effect exists to prevent.
    local hitSeverity = profile.strength / getMaxEnergy(getLevel());
    followCamera2DComponent:impact(CameraFx.playerHitBase + CameraFx.playerHitScale * hitSeverity);

    log("[PrehistoricLax] Player hit for " .. toString(profile.strength) .. " -> energy: " .. toString(getEnergy()));

    -- The last hit: applyDamage already requested the RagDollState, which takes over from here.
    if (getEnergy() <= 0) then
        do return end;
    end

    invulnerableTimer = PLAYER_IFRAME_TIME;
    blinkTimer = PLAYER_IFRAME_BLINK_INTERVAL;

    -- Away from the enemy. Standing exactly on top of each other: backwards from the facing.
    local directionX = -getFacingSign();
    if (playerPosition.x > sourcePosition.x) then
        directionX = 1;
    elseif (playerPosition.x < sourcePosition.x) then
        directionX = -1;
    end

    knockbackVelocityX = directionX * profile.playerKnockbackHorizontal;
    knockbackVelocityUp = profile.playerKnockbackUp;
    knockbackTime = profile.playerKnockbackTime;
    playerController:requestState("KnockbackState");
end

-- A jump away without damage, done by a scene script (Level42/EmmaFightLevel42.lua: Lax dodges Emma's first blow). The KnockbackState
-- throws him like a hit, but with the salto instead of the damage clip. directionX +1 / -1, the velocities in m/s, time in seconds.
-- Returns false, if the player can not jump now (no player, ragdoll, portal, already thrown).
function playerDodgeJump(directionX, velocityX, velocityUp, time)
    if (nil == playerController or false == playerController:isInState("WalkingStateJumpNRun")) then
        return false;
    end
    knockbackVelocityX = directionX * velocityX;
    knockbackVelocityUp = velocityUp;
    knockbackTime = time;
    KnockbackState.animation = AnimationBlender.ANIM_SALTO;
    playerController:requestState("KnockbackState");
    return true;
end

-- Poisoned water (Level40, the 'Sea' mode of Water.lua, see SEA in init.lua): a nip without knockback. The knockback state would fight the
-- floating of the water, and the player has to swim back to the boat anyway. A short blink shows it, the interval comes from Water.lua.
-- Returns true, if the player was hurt (not during the i-frames of an enemy hit, a ragdoll or a portal, see canPlayerBeHit).
function hurtPlayerByPoison(amount)
    if (false == canPlayerBeHit()) then
        return false;
    end

    stopAttack();
    interruptMonk();

    applyDamage(amount);

    hitParticle:setGlobalPosition(prehistoricLax:getPosition());
    if (hitParticle:isPlaying() == false or hitParticle:isActivated() == false) then
        hitParticle:setActivated(true);
    end
    hurtSound:setActivated(true);
    followCamera2DComponent:impact(CameraFx.playerHitBase * 0.5);

    log("[PrehistoricLax] Poisoned water: -" .. toString(amount) .. " -> energy: " .. toString(getEnergy()));

    if (getEnergy() > 0) then
        invulnerableTimer = SEA.blinkTime;
        blinkTimer = PLAYER_IFRAME_BLINK_INTERVAL;
    end
    return true;
end
-- Water.lua is a module of its own, see the note at _G.holdTalk.
_G.hurtPlayerByPoison = hurtPlayerByPoison;

-- +1 = enemy looks to the right (+X), -1 = to the left, 0 = looks along the depth axis (no clear side).
function getEnemyFacingSign(enemyGameObject)
    local forward = enemyGameObject:getOrientation() * enemyGameObject:getDefaultDirection();
    if (forward.x > 0.1) then
        return 1;
    elseif (forward.x < -0.1) then
        return -1;
    end
    return 0;
end

-- An enemy only attacks what is in front of it. The player only moves along X/Y, so X is enough.
function isEnemyFacingPlayer(enemyGameObject)
    local facing = getEnemyFacingSign(enemyGameObject);
    if (facing == 0) then
        return true;
    end

    local towardsPlayerX = prehistoricLax:getPosition().x - enemyGameObject:getPosition().x;
    return towardsPlayerX * facing >= 0;
end

function isPlayerInReach(enemyGameObject, profile)
    local delta = prehistoricLax:getPosition() - enemyGameObject:getPosition();
    return math.abs(delta.x) <= profile.attackReach and math.abs(delta.y) <= profile.attackReachVertical;
end

-- Trade rule: the player's swing is in its damage window and he faces the enemy. Reads the same
-- attackHitActive flag the cudgel event is driven from, instead of testing the overlay progress a
-- second time - two separate tests of the same thing is how they drift apart.
function isPlayerSwingBeatingEnemy(enemyGameObject)
    if (false == attackHitActive) then
        return false;
    end

    local towardsEnemyX = enemyGameObject:getPosition().x - prehistoricLax:getPosition().x;
    return towardsEnemyX * getFacingSign() > 0;
end

-- Enemy combat rules (enemy balance plan). The common values are in ENEMY_COMBAT (init.lua), per enemy in EnemyProfiles:
--   telegraphTime  the wind-up: the attack clip starts slowed down (ENEMY_COMBAT.telegraphClipSpeed) for this long, only then the blow
--                  comes. The player sees it coming. A counter gets ENEMY_COMBAT.counterTelegraphFactor of it. Missing or 0 = no wind-up.
--   activeTime     after the impact delay the blow is checked every frame for this long, the first overlap hits (default ENEMY_COMBAT.activeTime).
--   impactReach    how far IN FRONT of its middle the blow reaches (default attackReach). Behind its middle only ENEMY_COMBAT.behindReach.
--   poise          after this many hits within ENEMY_COMBAT.poiseWindow it breaks out with a counter. Hits in its recovery count double.
--   antiAirAfter   after this many hits in a row out of a jump it strikes upwards (a counter that reaches ENEMY_COMBAT.antiAirReachVertical higher).
--   onlyGrounded   its blow only hurts a player on the ground (the beaver's tail wave): jumping over it is the dodge.
--   feintEvery     every so many attacks the wind-up ends without a blow (the feint of the velociraptor), no "Telegraph" sound.
--   comboCount     so many blows in a row, the next one right after the recovery of the last (the gorilla's double roll).
--   openAnimation  AnimationBlender constant played for openTime after the last blow of an attack: it stands open (the gorilla beats
--   openTime       its chest). No attack during it, hits count double for the poise.
-- Hard does not change any of these times, only the strength, see DifficultyLevels.

-- true while the player is in the air (jump, fall). The same test onBossStrike uses for onlyGrounded.
function isPlayerAirborne()
    if (nil == playerController or nil == prehistoricLax) then
        return false;
    end
    local heightAboveGround = playerController:getHeight() - prehistoricLax:getBottomOffset().y;
    return heightAboveGround > FootSlope.AIR_HEIGHT;
end
-- The scripts of the enemies are modules of their own (Brachiosaurus.lua: anti-air), see the note at _G.holdTalk.
_G.isPlayerAirborne = isPlayerAirborne;

-- Dazed by a stomp (the brachiosaurus, Brachiosaurus.lua): for 'seconds' he can not walk, jump or swing and looks around (Boy 1 Look Side).
-- Only on the ground, a jump over the shock wave is the dodge. A longer daze replaces a shorter one, a shorter one changes nothing.
Daze = { timer = 0 };

function dazePlayer(seconds)
    if (nil == playerController or true == isPlayerAirborne() or false == playerController:isInState("WalkingStateJumpNRun")) then
        do return end;
    end
    if (Daze.timer <= 0) then
        playerController:lockMovement("daze", true);
        if (true == isAttacking) then
            stopAttack();
        end
        animationBlender:blend5(AnimationBlender.ANIM_NO_IDEA, AnimationBlender.BLEND_WHILE_ANIMATING, 0.15, true);
    end
    Daze.timer = math.max(Daze.timer, seconds);
end
_G.dazePlayer = dazePlayer;

function isPlayerDazed()
    return Daze.timer > 0;
end

-- Carried by a flying enemy (the red pterodactyl, Pterodactyl2.lua): it calls grabPlayer once, then holdGrabbedPlayer every frame with the
-- point where his feet hang, and releasePlayer at the end. Meanwhile he can not walk or jump (lockMovement), only swing: every swing
-- started while he hangs is counted (getGrabSwingCount), the bird lets go after enough of them. His body is pulled to the point by its
-- velocity (GRAB.followFactor, at most GRAB.maxSpeed). Without a call of holdGrabbedPlayer for GRAB.staleTime (the bird is gone) or
-- after a hit that throws him back (another state), he is free again.
GRAB = { followFactor = 12.0, maxSpeed = 14.0, staleTime = 0.3 };
Grab = { enemyId = nil, target = nil, staleTimer = 0, swings = 0 };

function grabPlayer(enemyId)
    if (nil ~= Grab.enemyId or nil == playerController or false == playerController:isInState("WalkingStateJumpNRun") or false == canPlayerBeHit()) then
        return false;
    end
    -- Someone else holds the movement lock (kick, daze): no grab.
    if (true == isKicking() or true == isPlayerDazed()) then
        return false;
    end
    playerController:lockMovement("grab", true);
    Grab.enemyId = enemyId;
    Grab.target = nil;
    Grab.staleTimer = 0;
    Grab.swings = 0;
    return true;
end
_G.grabPlayer = grabPlayer;

function holdGrabbedPlayer(enemyId, position)
    if (Grab.enemyId ~= enemyId) then
        do return end;
    end
    Grab.target = position;
    Grab.staleTimer = 0;
end
_G.holdGrabbedPlayer = holdGrabbedPlayer;

function releasePlayer(enemyId)
    if (nil == Grab.enemyId or (nil ~= enemyId and Grab.enemyId ~= enemyId)) then
        do return end;
    end
    Grab.enemyId = nil;
    Grab.target = nil;
    playerController:lockMovement("grab", false);
    -- He falls from here: the latched velocity must not hold him in the air.
    local physicsComponent = playerController:getPhysicsComponent();
    local velocity = physicsComponent:getVelocity();
    physicsComponent:applyRequiredForceForVelocity(Vector3(velocity.x, math.min(velocity.y, 0), 0));
    physicsComponent:setVerticalLatchFree();
end
_G.releasePlayer = releasePlayer;

function isPlayerGrabbedBy(enemyId)
    return nil ~= Grab.enemyId and Grab.enemyId == enemyId;
end
_G.isPlayerGrabbedBy = isPlayerGrabbedBy;

function getGrabSwingCount()
    return Grab.swings;
end
_G.getGrabSwingCount = getGrabSwingCount;

function updateGrab(dt)
    if (nil == Grab.enemyId) then
        do return end;
    end
    Grab.staleTimer = Grab.staleTimer + dt;
    if (Grab.staleTimer > GRAB.staleTime or false == playerController:isInState("WalkingStateJumpNRun")) then
        releasePlayer(nil);
        do return end;
    end
    if (nil == Grab.target) then
        do return end;
    end
    local delta = Grab.target - prehistoricLax:getPosition();
    local velocity = Vector3(delta.x * GRAB.followFactor, delta.y * GRAB.followFactor, 0);
    local speed = velocity:length();
    if (speed > GRAB.maxSpeed) then
        velocity = velocity * (GRAB.maxSpeed / speed);
    end
    playerController:getPhysicsComponent():applyRequiredForceForVelocity(velocity);
end

function updateDaze(dt)
    if (Daze.timer <= 0) then
        do return end;
    end
    Daze.timer = Daze.timer - dt;
    if (Daze.timer <= 0) then
        Daze.timer = 0;
        playerController:lockMovement("daze", false);
        animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
    end
end

-- Whether the player is within the blow. Attention: formerly the reach was measured from the enemy's MIDDLE to both sides, plus a tolerance
-- of 0.25, and it grew with the distance at the start of the attack. The player was hit far behind the visible claw ("late hits").
-- Now: only in front of it (along its facing) up to impactReach, behind its middle only behindReach (he stands in its body), no tolerance.
-- Only an attack started by touching its body (byContact, a long enemy) may reach a bit further, at most contactReachExtra.
-- An anti-air counter reaches antiAirReachVertical higher.
function isPlayerInImpactReach(enemyGameObject, profile, state)
    local reachFront = profile.impactReach or profile.attackReach;
    local reachY = profile.attackReachVertical;
    if (nil ~= state) then
        if (true == state.byContact) then
            reachFront = math.max(reachFront, math.min(state.startDistanceX or 0, reachFront + ENEMY_COMBAT.contactReachExtra));
        end
        if (true == state.antiAir) then
            reachY = reachY + ENEMY_COMBAT.antiAirReachVertical;
        end
    end

    local delta = prehistoricLax:getPosition() - enemyGameObject:getPosition();
    if (math.abs(delta.y) > reachY) then
        return false;
    end

    local facing = getEnemyFacingSign(enemyGameObject);
    if (0 == facing) then
        return math.abs(delta.x) <= reachFront;
    end
    local front = delta.x * facing;
    return front >= -ENEMY_COMBAT.behindReach and front <= reachFront;
end

-- One check of the blow in its active window. Returns true when the blow is over (it hit, or the player's swing won the exchange), false
-- when it missed in this frame (turned away, out of reach, in the air over a ground wave): the window goes on and checks again.
function resolveEnemyImpact(enemyGameObject, profile, state)
    local isCounter = state ~= nil and true == state.isCounter;

    -- Turned away in the meantime: misses (for now).
    if (false == isEnemyFacingPlayer(enemyGameObject)) then
        return false;
    end

    -- Stepped or jumped out of the reach in time: dodged (for now).
    if (false == isPlayerInImpactReach(enemyGameObject, profile, state)) then
        return false;
    end

    -- A wave along the ground: jumping over it is the dodge.
    if (true == profile.onlyGrounded and true == isPlayerAirborne()) then
        return false;
    end

    -- The player's swing won the exchange. Not against a counter: that one comes because he hit.
    if (false == isCounter and true == isPlayerSwingBeatingEnemy(enemyGameObject)) then
        return true;
    end

    -- The sound of the blow ("Attack", e.g. the rhino's kick), only if it really hurts (no i-frames).
    if (true == canPlayerBeHit()) then
        playEnemyAttackSound(enemyGameObject);
    end
    hitPlayer(enemyGameObject:getPosition(), profile);
    return true;
end

-- The wind-up of an attack in seconds: the profile's telegraphTime, a counter only a part of it (it comes because he was hit).
function getEnemyTelegraphTime(profile, isCounter)
    local telegraphTime = profile.telegraphTime or 0;
    if (true == isCounter) then
        telegraphTime = telegraphTime * ENEMY_COMBAT.counterTelegraphFactor;
    end
    return telegraphTime;
end

-- The impact moment: the first check right away, then every frame for activeTime.
function beginEnemyBlow(enemyGameObject, profile, state)
    state.impactTimer = -1;
    state.activeTimer = 0;
    if (true == resolveEnemyImpact(enemyGameObject, profile, state)) then
        do return end;
    end
    state.activeTimer = profile.activeTime or ENEMY_COMBAT.activeTime;
end

-- Back to the normal clip speed after the wind-up. Attention: setAnimationSpeed is the speed of the blender (also for the clips blended
-- later), it must never stay slowed, see resetEnemyCombat.
function endEnemyTelegraph(enemyGameObject, state)
    if (true == state.slowed) then
        state.slowed = false;
        if (nil ~= enemyGameObject) then
            enemyGameObject:getAnimationComponentV2():getAnimationBlender():setAnimationSpeed(1.0);
        end
    end
end

-- isCounter: the enemy strikes back right after a hit (see Enemy combat, 6.). Ignores the cooldown, but never starts a second
-- attack while one is still running.
-- options: optional table. byContact = started by touching its body (onPlayerEnemyContactOnce), antiAir = the counter upwards (poise).
function startEnemyAttack(enemyGameObject, profile, isCounter, options)
    local enemyId = enemyGameObject:getId();
    local state = enemyCombat[enemyId];

    -- Still attacking or cooling down.
    if (state ~= nil and (state.telegraphTimer > 0 or state.recoverTimer > 0 or state.impactTimer >= 0 or state.activeTimer > 0 or state.openTimer > 0)) then
        do return end;
    end
    if (state ~= nil and state.cooldownTimer > 0 and true ~= isCounter) then
        do return end;
    end

    -- Attention: looping on purpose. A non looping clip blocks every other blend until it is
    -- complete, and the enemy's MovingBehavior slows the clip down while the enemy stands still
    -- (pressed against the player) - the enemy got stuck in its attack. The recover timer below
    -- ends the attack instead.
    local animationBlender = enemyGameObject:getAnimationComponentV2():getAnimationBlender();
    animationBlender:blend5(AnimationBlender.ANIM_ATTACK_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, true);

    state = {};
    state.profile = profile;
    state.isCounter = true == isCounter;
    state.byContact = nil ~= options and true == options.byContact;
    state.antiAir = nil ~= options and true == options.antiAir;
    state.telegraphTimer = getEnemyTelegraphTime(profile, isCounter);
    -- The counter of a hit from the front (profile.frontCounter) has its own wind-up.
    if (nil ~= options and nil ~= options.telegraphTime) then
        state.telegraphTimer = options.telegraphTime;
    end
    state.activeTimer = 0;
    state.slowed = false;
    -- The cooldown is measured from the attack start, the wind-up comes on top.
    state.cooldownTimer = profile.attackCooldown + state.telegraphTimer;
    -- Both count from the END of the wind-up. The wind-up already played telegraphTime * telegraphClipSpeed of the clip, so the impact
    -- comes that much earlier: the blow lands on the same frame of the clip as without a wind-up.
    state.impactTimer = math.max(0, profile.attackImpactDelay - state.telegraphTimer * ENEMY_COMBAT.telegraphClipSpeed);
    state.recoverTimer = profile.attackDuration;
    local startDelta = prehistoricLax:getPosition() - enemyGameObject:getPosition();
    state.startDistanceX = math.abs(startDelta.x);
    state.startDistanceY = math.abs(startDelta.y);
    state.openTimer = 0;
    -- The blows that follow this one (comboCount). A counter is always a single blow.
    state.comboLeft = 0;
    if (true ~= isCounter) then
        state.comboLeft = math.max(0, (profile.comboCount or 1) - 1);
    end
    -- Every feintEvery-th attack (not a counter) is a feint: the wind-up only.
    local attackCount = (enemyBalance.attackCounts[enemyId] or 0) + 1;
    enemyBalance.attackCounts[enemyId] = attackCount;
    state.feint = true ~= isCounter and nil ~= profile.feintEvery and state.telegraphTimer > 0 and 0 == attackCount % profile.feintEvery;
    enemyCombat[enemyId] = state;

    if (state.telegraphTimer > 0) then
        -- The wind-up: the attack clip slowed down, and the sound "Telegraph" if the enemy has one. The feint has no sound: that is how
        -- the player can tell it.
        animationBlender:setAnimationSpeed(ENEMY_COMBAT.telegraphClipSpeed);
        state.slowed = true;
        if (false == state.feint) then
            playEnemyTelegraphSound(enemyGameObject);
        end
        do return end;
    end

    if (profile.attackImpactDelay <= 0) then
        beginEnemyBlow(enemyGameObject, profile, state);
    end
end

-- The attack of the enemy is over (last blow and its recovery done, or its open time): EnemyAttackEndedEvent, its script may react (the
-- gorilla runs off, Gorilla.lua).
function sendEnemyAttackEnded(enemyId, state)
    local eventData = {};
    eventData["enemyId"] = enemyId;
    eventData["isCounter"] = true == state.isCounter;
    AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyAttackEndedEvent, eventData);
end

-- Advances one enemy's attack. Returns false if the entry can be dropped.
function updateSingleEnemyCombat(enemyId, state, dt)
    local enemyGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(enemyId);
    if (nil == enemyGameObject) then
        return false;
    end
    local profile = state.profile;

    if (state.cooldownTimer > 0) then
        state.cooldownTimer = state.cooldownTimer - dt;
    end

    -- The wind-up: nothing else runs, the clip plays slowed.
    if (state.telegraphTimer > 0) then
        state.telegraphTimer = state.telegraphTimer - dt;
        if (state.telegraphTimer > 0) then
            return true;
        end
        state.telegraphTimer = 0;
        endEnemyTelegraph(enemyGameObject, state);
        if (true == state.feint) then
            -- The feint: no blow, back to its locomotion. After a short pause it attacks for real.
            state.impactTimer = -1;
            state.recoverTimer = 0;
            state.comboLeft = 0;
            state.cooldownTimer = ENEMY_COMBAT.feintPause;
            enemyGameObject:getAnimationComponentV2():getAnimationBlender():blend5(AnimationBlender[profile.locomotionAnimation], AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
            return true;
        end
        if (state.impactTimer <= 0) then
            beginEnemyBlow(enemyGameObject, profile, state);
        end
        return true;
    end

    if (state.impactTimer >= 0) then
        state.impactTimer = state.impactTimer - dt;
        if (state.impactTimer <= 0) then
            beginEnemyBlow(enemyGameObject, profile, state);
        end
    elseif (state.activeTimer > 0) then
        -- The active window: every frame, the first overlap hits.
        state.activeTimer = state.activeTimer - dt;
        if (true == resolveEnemyImpact(enemyGameObject, profile, state) or state.activeTimer <= 0) then
            state.activeTimer = 0;
        end
    end

    if (state.recoverTimer > 0) then
        state.recoverTimer = state.recoverTimer - dt;
        if (state.recoverTimer <= 0) then
            state.recoverTimer = 0;
            local animationBlender = enemyGameObject:getAnimationComponentV2():getAnimationBlender();
            local openAnimation = nil;
            if (nil ~= profile.openAnimation) then
                openAnimation = AnimationBlender[profile.openAnimation];
            end
            if (state.comboLeft > 0) then
                -- The next blow of the combo, right away: the clip loops on, no new wind-up.
                state.comboLeft = state.comboLeft - 1;
                state.impactTimer = profile.attackImpactDelay;
                state.recoverTimer = profile.attackDuration;
                state.cooldownTimer = math.max(state.cooldownTimer, profile.attackCooldown);
            elseif (nil ~= openAnimation and (profile.openTime or 0) > 0) then
                -- Stands open after the last blow (the gorilla beats its chest): the window for the player.
                state.openTimer = profile.openTime;
                state.cooldownTimer = math.max(state.cooldownTimer, profile.openTime);
                animationBlender:blend5(openAnimation, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
            else
                -- Back to walking / running after the attack.
                animationBlender:blend5(AnimationBlender[profile.locomotionAnimation], AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
                sendEnemyAttackEnded(enemyId, state);
            end
        end
    end

    if (state.openTimer > 0) then
        state.openTimer = state.openTimer - dt;
        if (state.openTimer <= 0) then
            state.openTimer = 0;
            enemyGameObject:getAnimationComponentV2():getAnimationBlender():blend5(AnimationBlender[profile.locomotionAnimation], AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
            sendEnemyAttackEnded(enemyId, state);
        end
    end

    -- Done: the next EnemyNearPlayerEvent starts the next attack.
    return state.cooldownTimer > 0 or state.recoverTimer > 0 or state.impactTimer >= 0 or state.activeTimer > 0 or state.openTimer > 0;
end

-- The break-out after a series of hits (poise) or the strike upwards (anti-air) is due: a counter. It comes after the enemy's flinch
-- (damageDuration), so its own script does not blend the damage clip over it. An attack that is only recovering is ended for it.
function fireEnemyPoiseCounter(enemyId, antiAir)
    if (true == deadEnemies[enemyId]) then
        do return end;
    end
    local enemyGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(enemyId);
    if (nil == enemyGameObject) then
        do return end;
    end

    local state = enemyCombat[enemyId];
    if (nil ~= state and state.telegraphTimer <= 0 and state.impactTimer < 0 and state.activeTimer <= 0) then
        enemyCombat[enemyId] = nil;
    end

    local options = {};
    options.antiAir = true == antiAir;
    tryStartEnemyAttack(enemyGameObject, true, options);
end

-- Counts down the poise windows and fires the due counters.
function updateEnemyPoise(dt)
    local finishedEnemyIds = {};
    for enemyId, poise in pairs(enemyBalance.poise) do
        if (poise.counterTimer > 0) then
            poise.counterTimer = poise.counterTimer - dt;
            if (poise.counterTimer <= 0) then
                poise.counterTimer = 0;
                fireEnemyPoiseCounter(enemyId, poise.counterAntiAir);
            end
        end
        poise.windowTimer = poise.windowTimer - dt;
        if (poise.windowTimer <= 0 and poise.counterTimer <= 0) then
            table.insert(finishedEnemyIds, enemyId);
        end
    end

    for i = 1, #finishedEnemyIds do
        enemyBalance.poise[finishedEnemyIds[i]] = nil;
    end
end

function updateEnemyCombat(dt)
    local finishedEnemyIds = {};

    for enemyId, state in pairs(enemyCombat) do
        if (false == updateSingleEnemyCombat(enemyId, state, dt)) then
            table.insert(finishedEnemyIds, enemyId);
        end
    end

    for i = 1, #finishedEnemyIds do
        enemyCombat[finishedEnemyIds[i]] = nil;
    end

    updateEnemyPoise(dt);
end

-- Drops every running attack and the poise of all enemies (respawn, scene change). An enemy in its wind-up gets its clip speed back,
-- else it would stay slowed forever.
function resetEnemyCombat()
    for enemyId, state in pairs(enemyCombat) do
        if (true == state.slowed) then
            endEnemyTelegraph(AppStateManager:getGameObjectController():getGameObjectFromId(enemyId), state);
        end
    end
    enemyCombat = {};
    enemyBalance.poise = {};
    enemyBalance.attackCounts = {};
end

-- I-frames and blink.
function updateHitReaction(dt)
    if (invulnerableTimer > 0) then
        invulnerableTimer = invulnerableTimer - dt;

        blinkTimer = blinkTimer - dt;
        if (blinkTimer <= 0) then
            -- The lucky star blinks faster than the i-frames of a hit.
            blinkTimer = getHitBlinkInterval();
            setPlayerVisible(false == playerBlinkVisible);
        end

        if (invulnerableTimer <= 0) then
            invulnerableTimer = 0;
            setPlayerVisible(true);
        end
    end

end

-- Tells the cudgel script whether a real swing is going on and in which direction.
function sendAttackEvent(isActive)
    local eventData = {};
    eventData["isActive"] = isActive;
    eventData["attackId"] = attackId;
    eventData["attackDirectionX"] = getFacingSign();
    -- "up", "down" or "front", see DIRECTIONAL_SWING. WeaponStick.lua lets the down swing hit an enemy below the player.
    eventData["swing"] = DirectionalSwing.direction or "front";
    if (true == isHeavyAttack) then
        eventData["damageFactor"] = HEAVY_ATTACK_DAMAGE_FACTOR;
        eventData["knockbackFactor"] = HEAVY_ATTACK_KNOCKBACK_FACTOR;
    else
        eventData["damageFactor"] = 1.0;
        eventData["knockbackFactor"] = 1.0;
    end
    AppStateManager:getScriptEventManager():queueEvent(EventType.PlayerAttackEvent, eventData);
end

-- Opens and closes the damage window. Separate from starting and stopping the swing, because the
-- two have different lengths: the swing owns the whole clip plus its fade, the window owns the
-- part of the clip where the weapon is actually travelling.
function setAttackHitActive(active)
    if (active == attackHitActive) then
        do return end;
    end

    attackHitActive = active;
    sendAttackEvent(active);
end

-- The direction of a swing from the stick / arrow keys at the moment of the attack key (DIRECTIONAL_SWING): up = "up", down = "down"
-- (in the air, and on the ground while he ducks: the arm swings down over the duck pose), else nil (the normal swing). Only if the
-- skeleton has the clip.
function getSwingDirectionFromInput()
    if (nil == inputDeviceComponent) then
        return nil;
    end
    if (true == DirectionalSwing.hasUp and true == inputDeviceComponent:isActionDown(NOWA_A_UP)) then
        return "up";
    end
    if (true == DirectionalSwing.hasDown and true == inputDeviceComponent:isActionDown(NOWA_A_DOWN)) then
        return "down";
    end
    -- Why a swing became the normal one although up or down was held (clip missing).
    if (true == inputDeviceComponent:isActionDown(NOWA_A_UP) or true == inputDeviceComponent:isActionDown(NOWA_A_DOWN)) then
        log("[DirectionalSwing] normal swing: up " .. toString(inputDeviceComponent:isActionDown(NOWA_A_UP)) .. " down " .. toString(inputDeviceComponent:isActionDown(NOWA_A_DOWN))
            .. " airborne " .. toString(isPlayerAirborne()) .. " hasUp " .. toString(DirectionalSwing.hasUp) .. " hasDown " .. toString(DirectionalSwing.hasDown));
    end
    return nil;
end

-- The down swing hit (or was blocked by) an enemy below the player: he bounces off it once per swing, like on a spring.
function bounceFromDownSwing(enemyId)
    if (false == isAttacking or "down" ~= DirectionalSwing.direction or DirectionalSwing.bouncedAttackId == attackId) then
        do return end;
    end
    local enemyGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(enemyId);
    if (nil == enemyGameObject or enemyGameObject:getPosition().y >= prehistoricLax:getPosition().y) then
        do return end;
    end
    DirectionalSwing.bouncedAttackId = attackId;
    local physicsComponent = playerController:getPhysicsComponent();
    physicsComponent:applyRequiredForceForJumpVelocity(Vector3(physicsComponent:getVelocity().x, DIRECTIONAL_SWING.downBounceVelocity, 0));
end

-- heavy: the heavy blow of the black belt (ANIM_ATTACK_4, "Boy 1 Punch 2") instead of the punch.
-- direction: "up" / "down" for the directional swings (getSwingDirectionFromInput), nil = the normal swing to the front.
function startAttack(heavy, direction)
    -- A new swing gets a new id, see attackId.
    attackId = attackId + 1;
    attackTime = 0;
    attackHitActive = false;
    isHeavyAttack = (true == heavy);
    DirectionalSwing.direction = nil;
    if (false == isHeavyAttack) then
        DirectionalSwing.direction = direction;
    end
    -- A blow breaks the meditation.
    interruptMonk();

    if ("up" == DirectionalSwing.direction) then
        animationBlender:setOverlaySpeed(DIRECTIONAL_SWING.upSpeed);
        animationBlender:setOverlayAnimationForBoneChain1(AnimationBlender.ANIM_SLICE_VERTICAL, ATTACK_OVERLAY_BONE, ATTACK_BLEND_IN, false);
    elseif ("down" == DirectionalSwing.direction) then
        animationBlender:setOverlaySpeed(DIRECTIONAL_SWING.downSpeed);
        animationBlender:setOverlayAnimationForBoneChain1(AnimationBlender.ANIM_SLICE_HORIZONTAL, ATTACK_OVERLAY_BONE, ATTACK_BLEND_IN, false);
    -- The blow is slower than the punch: that is its disadvantage.
    elseif (true == isHeavyAttack) then
        animationBlender:setOverlaySpeed(HEAVY_ATTACK_SPEED);
    animationBlender:setOverlayAnimationForBoneChain1(AnimationBlender.ANIM_ATTACK_1, ATTACK_OVERLAY_BONE, ATTACK_BLEND_IN, false);
    else
        animationBlender:setOverlaySpeed(ATTACK_SPEED);
        animationBlender:setOverlayAnimationForBoneChain1(AnimationBlender.ANIM_ATTACK_1, ATTACK_OVERLAY_BONE, ATTACK_BLEND_IN, false);
    end
    isAttacking = true;

    -- Every swing whooshes (front, up, down and the heavy blow), whether it hits or not. The hit sound comes from the weapon.
    -- Off and on again, so a quick next swing restarts it. Missing in global.scene: silent.
    local swingSound = prehistoricLax:getSimpleSoundComponentFromName("Swing");
    if (nil ~= swingSound) then
        swingSound:setActivated(false);
        swingSound:setActivated(true);
    end

    -- No PlayerAttackEvent here. The swing starts, the damage window does not - updateAttack
    -- opens it once the clip reaches ATTACK_HIT_START.
end

function stopAttack()
    if (false == isAttacking) then
        do return end;
    end

    isAttacking = false;
    attackTime = 0;

    -- Closes the window if it is still open, e.g. when the swing is cut short mid hit.
    setAttackHitActive(false);
    isHeavyAttack = false;
    DirectionalSwing.direction = nil;

    -- A non looping overlay fades itself out when the clip is over, so this is only needed when
    -- the swing is cut short - by a hit, a ragdoll, a portal or the safety timeout.
    if (true == animationBlender:isOverlayAnimationActive()) then
        animationBlender:clearOverlayAnimation(ATTACK_BLEND_IN);
    end
end

-- The swing timing. The walking state stays untouched and keeps animating the player while he hits.
function updateAttack(dt)
    if (false == isAttacking) then
        do return end;
    end

    -- Going down or stepping into a portal cancels the swing.
    if (false == playerController:isInState("WalkingStateJumpNRun")) then
        stopAttack();
        do return end;
    end

    attackTime = attackTime + dt;

    -- The damage window, driven off the clip's own progress. Opening and closing it on the
    -- FLANKS means the cudgel gets exactly two events per swing, and the one that closes it
    -- arrives while the weapon is still visibly in motion - not after the overlay has faded.
    local progress = animationBlender:getOverlayProgress();
    if ("up" == DirectionalSwing.direction) then
        setAttackHitActive(progress >= DIRECTIONAL_SWING.upHitStart and progress <= DIRECTIONAL_SWING.upHitEnd);
    elseif ("down" == DirectionalSwing.direction) then
        setAttackHitActive(progress >= DIRECTIONAL_SWING.downHitStart and progress <= DIRECTIONAL_SWING.downHitEnd);
    elseif (true == isHeavyAttack) then
        setAttackHitActive(progress >= HEAVY_ATTACK_HIT_START and progress <= HEAVY_ATTACK_HIT_END);
    else
    setAttackHitActive(progress >= ATTACK_HIT_START and progress <= ATTACK_HIT_END);
    end

    -- The swing is over only once the overlay is completely gone - clip finished AND faded out.
    -- Attention: isOverlayBlendingOut() must NOT be used here, it cuts off the fade back.
    if (false == animationBlender:isOverlayAnimationActive()) then
        stopAttack();
        do return end;
    end

    if (attackTime >= ATTACK_TIMEOUT) then
        log("[PrehistoricLax] Attack safety timeout - the animation blender was not ticked.");
        stopAttack();
    end
end

---------------------------------------------------------------------------------------------------
-- Click2Point
---------------------------------------------------------------------------------------------------

-- True, while the NPC of the last talk still has its speech bubble up. The player does not talk into it then, else both
-- bubbles are up at the same time. The answer of an NPC script (reactOnSpeechDone) does not go through say, it comes after
-- the NPC has switched its bubble off.
local function isNpcTalking()
    if (nil == Talking.npcId) then
        return false;
    end
    local npc = AppStateManager:getGameObjectController():getGameObjectFromId(Talking.npcId);
    local npcSpeechBubble = nil;
    if (nil ~= npc) then
        npcSpeechBubble = npc:getSpeechBubbleComponent();
    end
    if (nil == npcSpeechBubble or false == npcSpeechBubble:isActivated()) then
        Talking.npcId = nil;
        return false;
    end
    return true;
end

-- True, while the NPC of the talk shows its answer buttons (SpeechDecisionComponent, e.g. the speedrun elder in Level4) and waits for the
-- answer of the player.
local function isNpcDeciding()
    if (nil == Talking.npcId) then
        return false;
    end
    local npc = AppStateManager:getGameObjectController():getGameObjectFromId(Talking.npcId);
    if (nil == npc) then
        return false;
    end
    local decision = npc:getSpeechDecisionComponent();
    return nil ~= decision and true == decision:isActivated();
end

-- Everything the player says goes through here. Should the setters of the SpeechBubbleComponent be
-- named differently in lua, THIS is the only place that has to be adapted.
function say(text)
    if (true == isNpcTalking()) then
        do return end;
    end
    speechBubbleComponent:setActivated(false);
    -- Back to one caption: a sequence of sayLines that is still running would otherwise go on after this line.
    speechBubbleComponent:setCaptionCount(1);
    speechBubbleComponent:setCaption(text);
    speechBubbleComponent:setSpeechDuration(speechDurationFor(text));
    speechBubbleComponent:setActivated(true);
end

-- Several captions one after another, e.g. the explanation of a new item. Each caption stays up as long as its text needs.
function sayLines(lines)
    if (1 == #lines) then
        say(lines[1]);
        do return end;
    end
    if (true == isNpcTalking()) then
        do return end;
    end

    speechBubbleComponent:setActivated(false);
    speechBubbleComponent:setCaptionCount(#lines);
    for i = 1, #lines do
        -- Attention: the captions of the component start at index 0.
        speechBubbleComponent:setCaptionAt(i - 1, lines[i]);
        speechBubbleComponent:setSpeechDurationAt(i - 1, speechDurationFor(lines[i]));
    end
    speechBubbleComponent:restartSequence();
    speechBubbleComponent:setActivated(true);
end

-- First encounters: the first time the player meets a kind of creature, he comments on it in his speech bubble.
-- The kind is the TagName of the enemy (Rhino, Elephant, Coyote, Beaver, Pterodactyl, ...). A comment for a new kind
-- is just a new line in this table, nothing else has to be touched. Kinds that are not in the table say nothing.
-- The enemies are reported by the second area of the AreaOfInterestComponent (category Enemy), see the pickups in connect.
local FIRST_ENCOUNTER_SPEECHES = {
    Rhino = "What the heck? What kind of funny creatures are these? Haha!",
    Mammoth = "Holy mammoth! Better not stand in front of those tusks... but its back looks like a slide.",
    Frog = "Eww, a slimy frog! Its skin looks like acid. Better not touch it!",
    -- Attention: no Mandrill here. Its stones fly at once, the bubble would hide them. It is said with 'Look' (LOOK_ENEMY_TEXTS in init.lua).
    OrbitStone = "Stones flying in circles? Somebody here has too much time. Better keep my head out of the way.",
    -- Level35: the heads in the pits. Only the first one of the three says something (the TagNames differ, see EnemyProfiles in init.lua).
    BrachioBoss = "Long necks popping out of holes and spitting fire? Time to knock some heads!",
    -- TODO (Content): first comments on the other kinds (Elephant, Coyote, Crocodile, Beaver, Pterodactyl, new ones). Pattern:
    -- Crocodile = "<What Lax says when he sees the first one>",
};

-- The second area of the AreaOfInterestComponent is big: a creature in it can still be far off screen (Level14: the player falls in from
-- above and the orbit stones are far below). So the comment only comes, when the creature is this close (x and y distance to the player),
-- until then it waits in pendingFirstEncounters.
local FIRST_ENCOUNTER_RANGE_X = 7.0;
local FIRST_ENCOUNTER_RANGE_Y = 4.0;

-- Game object ids (strings), no pointers: a creature can be deleted while it waits. Global, so connect/update need no upvalue for it.
pendingFirstEncounters = {};

local function isFirstEncounterInSight(enemyGameObject)
    local player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    if (nil == player) then
        return true;
    end
    local delta = enemyGameObject:getPosition() - player:getPosition();
    return math.abs(delta.x) <= FIRST_ENCOUNTER_RANGE_X and math.abs(delta.y) <= FIRST_ENCOUNTER_RANGE_Y;
end

-- Only ONCE per playthrough: the flag is a world flag, so it is part of the save game and survives every scene
-- change and every respawn. The first rhino in Level1 triggers it, every rhino after it stays uncommented.
function reactOnFirstEncounter(enemyGameObject)
    local tagName = enemyGameObject:getTagName();
    local speech = FIRST_ENCOUNTER_SPEECHES[tagName];
    if (nil == speech) then
        return;
    end

    local key = "FirstEncounter_" .. tagName;
    if (true == isWorldFlagSet(key)) then
        return;
    end

    -- Still too far away: said later, see updatePendingFirstEncounters.
    if (false == isFirstEncounterInSight(enemyGameObject)) then
        pendingFirstEncounters[tostring(enemyGameObject:getId())] = true;
        return;
    end

    setWorldFlag(key);
    say(speech);
end

-- Called every frame from update: the waiting creatures, which came close enough by now.
function updatePendingFirstEncounters()
    if (nil == next(pendingFirstEncounters)) then
        return;
    end

    local controller = AppStateManager:getGameObjectController();
    for id in pairs(pendingFirstEncounters) do
        local enemy = controller:getGameObjectFromId(id);
        if (nil == enemy) then
            pendingFirstEncounters[id] = nil;
        elseif (true == isFirstEncounterInSight(enemy)) then
            pendingFirstEncounters[id] = nil;
            reactOnFirstEncounter(enemy);
        end
    end
end

-- Level entry: when the player comes into one of these scenes for the first time, he says the line after LEVEL_ENTRY_SPEECH_DELAY seconds
-- (the camera and the speech bubble are ready by then). Only ONCE per playthrough (world flag "LevelEntry_<scene>"), a respawn or a
-- second visit says nothing. A new level is just a new line in this table: one text or a list of texts (said one after another).
local LEVEL_ENTRY_SPEECHES = {
    -- The raptor hunts here: the second line tells the player how to trick it (Velociraptor.lua, ReturnHomeGoal).
    Level16 = { "Oh oh... I have a bad feeling in my stomach. Or is it because I am hungry?", "Danger is coming. I should hide behind a wall and duck." },
    -- The labyrinth in the fog with the lions (Lion.lua): hit them and they run away, but they come back.
    Level33 = { "So much fog... I can barely see my own feet.", "And something is growling in there. Something with a mane." },
};
local LEVEL_ENTRY_SPEECH_DELAY = 1.5;

-- Global, so connect/update need no upvalue for it. nil = nothing to say in this scene.
levelEntrySpeechTimer = nil;
levelEntrySpeechKey = nil;
levelEntrySpeechText = nil;

-- Called from connect.
function startLevelEntrySpeech()
    levelEntrySpeechTimer = nil;
    local sceneName = Core:getSceneName() or "";
    local speech = LEVEL_ENTRY_SPEECHES[sceneName];
    if (nil == speech) then
        return;
    end
    local key = "LevelEntry_" .. sceneName;
    if (true == isWorldFlagSet(key)) then
        return;
    end
    levelEntrySpeechKey = key;
    levelEntrySpeechText = speech;
    levelEntrySpeechTimer = LEVEL_ENTRY_SPEECH_DELAY;
end

-- Called every frame from update.
function updateLevelEntrySpeech(dt)
    if (nil == levelEntrySpeechTimer) then
        return;
    end
    levelEntrySpeechTimer = levelEntrySpeechTimer - dt;
    -- While an npc talks, say() would swallow the line: it waits until the npc is done.
    if (levelEntrySpeechTimer > 0.0 or true == isNpcTalking()) then
        return;
    end
    levelEntrySpeechTimer = nil;
    setWorldFlag(levelEntrySpeechKey);
    if ("table" == type(levelEntrySpeechText)) then
        sayLines(levelEntrySpeechText);
    else
        say(levelEntrySpeechText);
    end
end

-- 'Look' with no point of interest in front: the nearest creature with a text in LOOK_ENEMY_TEXTS (init.lua) within LOOK_ENEMY_RANGE_X/Y,
-- e.g. the mandrill. Returns its lines or nil.
function findLookEnemyLines()
    local player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    if (nil == player or nil == LOOK_ENEMY_TEXTS) then
        return nil;
    end

    local playerPosition = player:getPosition();
    local bestLines = nil;
    local bestDistance = math.huge;
    local enemies = AppStateManager:getGameObjectController():getGameObjectsFromCategory("Enemy");
    -- Attention: the table from C++ starts at index 0, so pairs().
    for key, object in pairs(enemies) do
        local enemy = AppStateManager:getGameObjectController():castGameObject(object);
        local lines = LOOK_ENEMY_TEXTS[enemy:getTagName()];
        if (nil ~= lines) then
            local delta = enemy:getPosition() - playerPosition;
            if (math.abs(delta.x) <= LOOK_ENEMY_RANGE_X and math.abs(delta.y) <= LOOK_ENEMY_RANGE_Y) then
                local distance = math.abs(delta.x) + math.abs(delta.y);
                if (distance < bestDistance) then
                    bestDistance = distance;
                    bestLines = lines;
                end
            end
        end
    end
    return bestLines;
end

-- 'Look' in front of a HeavyBrick without the strong cudgel (LOOK_HEAVY_BRICK in init.lua). Returns its lines or nil.
-- A HeavyBrick is found by TagName or category HeavyBrick (same rule as isHeavyBrick in WeaponStick.lua), a smashed one is skipped.
function findLookHeavyBrickLines()
    if (nil == LOOK_HEAVY_BRICK or true == isWorldFlagSet(ABILITY_STRONG_CUDGEL)) then
        return nil;
    end
    local player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    if (nil == player) then
        return nil;
    end

    local playerPosition = player:getPosition();
    local entry = LOOK_HEAVY_BRICK;

    local function findIn(objects)
        if (nil == objects) then
            return nil;
        end
        -- Attention: the table from C++ starts at index 0, so pairs() and not a numeric loop
        for key, object in pairs(objects) do
            local brick = AppStateManager:getGameObjectController():castGameObject(object);
            if (nil ~= brick) then
                local crumbleComponent = brick:getPhysicsCrumbleComponent();
                local isSmashed = (nil ~= crumbleComponent and true == crumbleComponent:isCrumbled());
                if (false == isSmashed) then
                    local delta = playerPosition - brick:getPosition();
                    if (math.abs(delta.x) <= entry.rangeX and delta.y >= -entry.belowY and delta.y <= entry.aboveY) then
                        return entry.lines;
                    end
                end
            end
        end
        return nil;
    end

    return findIn(AppStateManager:getGameObjectController():getGameObjectsFromTagName("HeavyBrick")) or findIn(AppStateManager:getGameObjectController():getGameObjectsFromCategory("HeavyBrick"));
end

-- 'Look' with no point of interest in front: big scenery from LOOK_SCENERY_TEXTS (init.lua), e.g. the giant tree, when the player stands in
-- front of it. Returns its lines or nil.
function findLookSceneryLines()
    if (nil == LOOK_SCENERY_TEXTS) then
        return nil;
    end
    local player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    if (nil == player) then
        return nil;
    end

    local playerPosition = player:getPosition();
    for name, entry in pairs(LOOK_SCENERY_TEXTS) do
        local scenery = AppStateManager:getGameObjectController():getGameObjectFromName(name);
        if (nil ~= scenery) then
            local delta = playerPosition - scenery:getPosition();
            if (math.abs(delta.x) <= entry.rangeX and delta.y >= -entry.belowY and delta.y <= entry.aboveY) then
                return entry.lines;
            end
        end
    end
    return nil;
end

-- Attention: taken items and opened key doors (isLockOpened). applyWorldState (MainGameObject.lua) deletes them in its connect, but deleteGameObject only deletes at the end of the
-- frame: the connect of this script still found them and kept their pointers. After the delete, updatePointOfInterest called getName on a freed
-- game object (crash on 'Continue' into a level with a taken meat, Meat1_2 in Level10). So they are left out here.
-- The same for a character that has left the level for good (world flag "Gone_<Scene>_<Name>", e.g. the elder of Level17 after the talk,
-- TeleportElderLevel17.lua deletes himself in his connect). Talk to the elder, leave Level17 and come back -> crash in getName.
local function isPointOfInterestGone(object, excludeId)
    return (nil ~= excludeId and object:getId() == excludeId) or true == isItemTaken(object) or true == isLockOpened(object)
        or true == isWorldFlagSet("Gone_" .. Core:getSceneName() .. "_" .. object:getName());
end

-- Collected ONCE per scene instead of per frame: getGameObjectsFromCategory walks all game objects
-- of the scene and compares strings, and update runs 120 times a second. The points of interest of a
-- level do not change - the only exception is an item the player takes, and takeItem rebuilds the
-- list afterwards.
-- excludeId: a game object that has just been deleted. deleteGameObject only deletes at the end of the frame, so it is still found
-- here - and the list would then hold a pointer to a destroyed game object (crash in getPosition in updatePointOfInterest).
function collectPointsOfInterest(excludeId)
    pointsOfInterest = {};

    for i = 1, #CLICK2POINT.poiCategories do
        local objects = AppStateManager:getGameObjectController():getGameObjectsFromCategory(CLICK2POINT.poiCategories[i]);

        -- Attention: the table from C++ is filled starting at index 0, so '#' and a numeric loop are
        -- both wrong here. pairs() does not care about the base.
        for key, object in pairs(objects) do
            local pointOfInterest = AppStateManager:getGameObjectController():castGameObject(object);
            if (false == isPointOfInterestGone(pointOfInterest, excludeId)) then
                pointsOfInterest[#pointsOfInterest + 1] = pointOfInterest;
            end
        end
    end

    -- The save points of this scene: they are found by their names (SAVEPOINTS in init.lua), so they need no category or
    -- TagName in the scene.
    -- Attention: formerly getGameObjectsFromNamePrefix("Savepoint_"). That uses Ogre::StringUtil::match, a wildcard match of the WHOLE
    -- name, so "Savepoint_" never matched "Savepoint_Level5" (it would need "Savepoint_*"). No save point was ever a point of interest,
    -- and 'Use' next to it was a plain refusal ("That does not fit anywhere."). Now each listed save point is looked up by its name.
    for i = 1, #SAVEPOINTS do
        local savepoint = AppStateManager:getGameObjectController():getGameObjectFromName(SAVEPOINTS[i].name);
        if (nil ~= savepoint and (nil == excludeId or savepoint:getId() ~= excludeId)) then
            pointsOfInterest[#pointsOfInterest + 1] = savepoint;
        end
    end

    -- Items that are taken with 'Take' although they are in the category Item (the life item), see CLICK2POINT_TAKE_ITEM_TAGS.
    -- A taken one is still there until its delayed delete, so it is left out.
    local items = AppStateManager:getGameObjectController():getGameObjectsFromCategory("Item");
    for key, object in pairs(items) do
        local item = AppStateManager:getGameObjectController():castGameObject(object);
        local itemId = item:getId();
        if (true == CLICK2POINT_TAKE_ITEM_TAGS[item:getTagName()] and false == isPointOfInterestGone(item, excludeId) and true ~= takenEnergyItems[itemId]) then
            pointsOfInterest[#pointsOfInterest + 1] = item;
        end
    end
end

function isSavepoint(gameObject)
    return nil ~= findSavepointIndex(gameObject:getName());
end

-- Sound and particle effect "Save" of the save point. A missing one is written to the log. setActivated(false) first,
-- so a second save restarts them - setActivated(true) on an already activated component does nothing.
function playSaveEffects(savepoint)
    -- The save point script (SavePoint.lua) sees the new number and lets its bubble flash and change the colour.
    Session.saveFlash = (Session.saveFlash or 0) + 1;
    Session.saveFlashName = savepoint:getName();

    local saveSound = savepoint:getSimpleSoundComponentFromName("Save");
    if (nil ~= saveSound) then
        saveSound:setActivated(false);
        saveSound:setActivated(true);
    else
        log("[PrehistoricLax] Save point '" .. savepoint:getName() .. "' has no SimpleSoundComponent with the name 'Save'.");
    end

    -- Any particle effect of the save point, if none is called "Save" (in Level3 it is "Save_1").
    local saveParticle = savepoint:getParticleFxComponentFromName("Save");
    if (nil == saveParticle) then
        saveParticle = savepoint:getParticleFxComponent();
    end
    if (nil ~= saveParticle) then
        saveParticle:setActivated(false);
        saveParticle:setActivated(true);
    end
end

-- Writes the save game a moment after 'Use', see SaveRequest.
function updateSaveRequest(dt)
    if (SaveRequest.cooldown > 0) then
        SaveRequest.cooldown = SaveRequest.cooldown - dt;
    end

    if (nil == SaveRequest.savepoint) then
        do return end;
    end

    SaveRequest.timer = SaveRequest.timer - dt;
    if (SaveRequest.timer > 0) then
        do return end;
    end

    local savepoint = SaveRequest.savepoint;
    SaveRequest.savepoint = nil;

    -- Attributes (energy, strength, experience, level, coins, killed enemies) go from the working copy into the global
    -- values, together with everything that is a world flag already. The name of the save point tells the save game where
    -- the player comes back, it has to be listed in SAVEPOINTS in init.lua.
    -- In a pcall, so an error in the save shows up in the log.
    local success, errorMessage = pcall(saveGame, savepoint:getName());
    if (false == success) then
        log("[PrehistoricLax] Saving at '" .. savepoint:getName() .. "' failed: " .. toString(errorMessage));
    end
end

-- The position the reach of the points of interest is measured from. Attention: the position of the player is at his feet. A point
-- of interest standing high (the save point in Level3 is at 1.9 above the floor) was then right at the border of the vertical reach.
-- From the middle of the body the reach goes evenly up and down.
function getPointOfInterestReachOrigin()
    local playerPosition = prehistoricLax:getPosition();
    return Vector3(playerPosition.x, playerPosition.y + prehistoricLax:getCenterOffset().y, playerPosition.z);
end

-- The middle (x) and the half width along x of the box of a game object in the world, as it really stands.
-- Attention: the origin of a mesh is not always its middle (the crate has it at the bottom) and getSize() is the unrotated size.
-- A tipped crate had its middle half a meter beside its position and its width along x changed, so the player could stand right
-- at it and still not lift it. The box (size, already scaled) is turned with the orientation of the game object.
function getWorldBoxX(gameObject)
    local size = gameObject:getSize();
    local scale = gameObject:getScale();
    local offset = gameObject:getCenterOffset();
    -- getCenterOffset scales the half size a second time (refreshSize: (min + size / 2) * scale with size already scaled).
    local localCenter = Vector3(offset.x - size.x * (scale.x - 1) * 0.5, offset.y - size.y * (scale.y - 1) * 0.5, offset.z - size.z * (scale.z - 1) * 0.5);
    local orientation = gameObject:getOrientation();
    local axisX = orientation * Vector3(1, 0, 0);
    local axisY = orientation * Vector3(0, 1, 0);
    local axisZ = orientation * Vector3(0, 0, 1);
    local centerX = gameObject:getPosition().x + (orientation * localCenter).x;
    local halfWidthX = (math.abs(axisX.x) * size.x + math.abs(axisY.x) * size.y + math.abs(axisZ.x) * size.z) * 0.5;
    return centerX, halfWidthX;
end

-- The horizontal distance to a point of interest, or nil if it is out of reach.
function getPointOfInterestDistance(pointOfInterest, origin)
    -- The object in the hand is no point of interest.
    if (true == isCarrying() and pointOfInterest:getId() == getCarriedObjectId()) then
        return nil;
    end

    -- A geocache that is not found yet resp. the treasure of a chest that is still closed: there, but hidden (HideOnConnect).
    if (true == isGeocacheObjectHidden(pointOfInterest:getName())) then
        return nil;
    end

    -- The wheel riddle (Level40/WheelPuzzle.lua): its chest and the item before they are there, the wheels once it is solved.
    if (nil ~= _G.isWheelPuzzleObjectHidden and true == _G.isWheelPuzzleObjectHidden(pointOfInterest:getName())) then
        return nil;
    end

    -- An NPC that is not there (hidden by its script, e.g. the speedrun elder in Level4), see setNpcAway in init.lua.
    if (true == isNpcAway(pointOfInterest)) then
        return nil;
    end

    -- The rewards of the piano (Level27): the bolt of Emma's song is not there before the song, the Buddha sits behind the locked door.
    if (true == isPianoRewardLocked(pointOfInterest:getName())) then
        return nil;
    end

    local delta = pointOfInterest:getPosition() - origin;
    if (math.abs(delta.y) <= CLICK2POINT.reachVertical and math.abs(delta.x) <= CLICK2POINT.reach) then
        -- Something to lift (a crate): only when the player stands right at it. The gap between the side of the player and the
        -- side of the object, not the distance of the middles, see CARRY.pickupReach.
        if ("Carryable" == getInteractionTag(pointOfInterest)) then
            local playerSize = prehistoricLax:getSize();
            local objectCenterX, objectHalfWidthX = getWorldBoxX(pointOfInterest);
            local gap = math.abs(objectCenterX - origin.x) - math.min(playerSize.x, playerSize.z) * 0.5 - objectHalfWidthX;
            if (gap > CARRY.pickupReach) then
                return nil;
            end
        end
        return math.abs(delta.x);
    end
    return nil;
end

-- The nearest point of interest within reach, or nil. Horizontal distance decides - in a 2.5D jump n
-- run that is what the player sees - the vertical reach only keeps the floor above from counting.
function updatePointOfInterest()
    local origin = getPointOfInterestReachOrigin();
    local nearestDistance = CLICK2POINT.reach;
    local nearest = nil;

    for i = 1, #pointsOfInterest do
        local distance = getPointOfInterestDistance(pointsOfInterest[i], origin);
        if (nil ~= distance and distance <= nearestDistance) then
            nearestDistance = distance;
            nearest = pointsOfInterest[i];
        end
    end

    currentPointOfInterest = nearest;
end

-- The key in CLICK2POINT_INTERACTIONS / CLICK2POINT_USE_ITEM for a point of interest: its TagName, "Pickup" for an item without
-- a TagName that carries an InventoryItemComponent (e.g. the speed shoes in Level5), "Savepoint" for the save points (found by name).
function getInteractionTag(pointOfInterest)
    if (true == isSavepoint(pointOfInterest)) then
        return "Savepoint";
    end

    local tagName = pointOfInterest:getTagName();
    if (("" == tagName or nil == tagName) and nil ~= pointOfInterest:getInventoryItemComponent()) then
        return "Pickup";
    end
    -- Crates and the like (category Object) without a TagName: something to lift, see CARRY.
    if (("" == tagName or nil == tagName) and "Object" == pointOfInterest:getCategory()) then
        return "Carryable";
    end
    return tagName;
end

-- true, if the verb does something at this point of interest.
function supportsVerb(pointOfInterest, verb)
    -- 'Look' with a text of its own for this game object, see LOOK_TEXTS in init.lua.
    if (verb == "Look" and nil ~= LOOK_TEXTS[pointOfInterest:getName()]) then
        return true;
    end

    local tagName = getInteractionTag(pointOfInterest);

    if (verb == "Use" and "" ~= selectedResourceName and nil ~= CLICK2POINT_USE_ITEM) then
        local uses = CLICK2POINT_USE_ITEM[tagName];
        if (nil ~= uses and nil ~= uses[selectedResourceName]) then
            return true;
        end
    end

    local interactions = CLICK2POINT_INTERACTIONS[tagName];
    return nil ~= interactions and nil ~= interactions[verb];
end

-- The point of interest a verb is meant for. Formerly only the nearest one counted: in Level3 the stone plate stands 1.5 next to the
-- save point, so 'Use' often hit the plate and the player said "That does not fit anywhere." instead of saving. Now the nearest
-- point of interest within reach, where the verb does something, wins. If there is none, the nearest one (for the refusal).
function findPointOfInterestForVerb(verb)
    if (nil == currentPointOfInterest or true == supportsVerb(currentPointOfInterest, verb)) then
        return currentPointOfInterest;
    end

    local origin = getPointOfInterestReachOrigin();
    local nearestDistance = CLICK2POINT.reach;
    local nearest = nil;

    for i = 1, #pointsOfInterest do
        local distance = getPointOfInterestDistance(pointsOfInterest[i], origin);
        if (nil ~= distance and distance <= nearestDistance and true == supportsVerb(pointsOfInterest[i], verb)) then
            nearestDistance = distance;
            nearest = pointsOfInterest[i];
        end
    end

    if (nil ~= nearest) then
        return nearest;
    end
    return currentPointOfInterest;
end

-- 'Take' on an item with an InventoryItemComponent (shoes, keys, ...). Called by PickupState in the middle of the pickup animation.
function takeItem(pointOfInterest)
    -- The same way walking into the item would do it, see onPlayerEnemyContactOnce.
    local inventoryItem = pointOfInterest:getInventoryItemComponent();
    -- Remembered for the next scene, global.scene brings an empty inventory again, see restoreInventory in init.lua.
    rememberInventoryItem(inventoryItem:getResourceName(), 1);
    inventoryItem:addQuantityToInventory(mainGameObject:getId(), 1, true);

    -- Attention: formerly missing. Remembers the item (it does not come back when the level is loaded again, and the
    -- flag ends up in the next save game) and switches on the ability it grants, e.g. the speed shoes.
    -- Before the delete, the key is built from the name of the item.
    setItemTaken(pointOfInterest);
    applyAbilities(prehistoricLax);

    -- The strong cudgel (Level35, STRONG_CUDGEL in init.lua): strength + strengthBonus for good. Taken only once (setItemTaken above), the
    -- strength is a global value, so it stays in the save game. The bigger stick: applyStrongCudgelScale in WeaponStick.lua.
    if (nil ~= STRONG_CUDGEL and pointOfInterest:getName() == STRONG_CUDGEL.itemName) then
        strength:setValueNumber(strength:getValueNumber() + STRONG_CUDGEL.strengthBonus);
        updateHud();
        playPlayerMagic(true);
        log("[PrehistoricLax] Strong cudgel -> strength: " .. strength:getValueNumber());
    end

    -- Items that bring something new explain it (see ITEM_PICKUP_SPEECHES in init.lua). Read before the delete.
    local pickupSpeech = ITEM_PICKUP_SPEECHES[pointOfInterest:getName()];

    local takenId = pointOfInterest:getId();
    AppStateManager:getGameObjectController():deleteGameObject(takenId);
    currentPointOfInterest = nil;

    moneySound:setActivated(true);
    if (nil ~= pickupSpeech) then
        sayLines(pickupSpeech);
    else
        say("Got it.");
    end

    -- The list holds the object that was just deleted, and the inventory has a new slot. The object is only destroyed at the
    -- end of the frame and would be collected again, so it is left out explicitly.
    collectPointsOfInterest(takenId);
    padFocusComponent:refreshFocusTargets();
end

-- 'Take' on meat, life or the lightning bolt. Called by PickupState in the middle of the pickup animation.
function takeEnergyPointOfInterest(pointOfInterest)
    local takenId = pointOfInterest:getId();
    takeEnergyItem(pointOfInterest);
    currentPointOfInterest = nil;

    collectPointsOfInterest(takenId);
    padFocusComponent:refreshFocusTargets();
end

-- Does what a verb actually does at a point of interest. Everything that changes the world sits
-- here, the tables in init.lua only say WHICH of these runs where.
function performAction(actionName, pointOfInterest)
    -- Items of Emma's shop used on the player himself (CLICK2POINT_USE_ON_SELF), see ENERGY_TANK and LUCKY_STAR in init.lua.
    if (actionName == "useEnergyTank") then
        useEnergyTank();
        do return end;
    end
    if (actionName == "useLuckyStar") then
        useLuckyStar();
        do return end;
    end
    if (actionName == "toggleHelmetLamp") then
        toggleHelmetLamp();
        do return end;
    end
    if (actionName == "useBomb") then
        useBomb();
        do return end;
    end

    -- The diving goggles on or off, see DIVING in init.lua.
    if (actionName == "toggleDivingGoggles") then
        setDivingGogglesOn(false == Diving.gogglesOn);
        if (true == Diving.gogglesOn) then
            say(randomLine(DIVING.gogglesOnLines));
        else
            say(randomLine(DIVING.gogglesOffLines));
        end
        do return end;
    end

    if (actionName == "pullLever") then
        -- A puzzle lever (LEVER_PUZZLES in init.lua, LeverPuzzle.lua) can be pulled again and again: no lever flag.
        LeverPull.puzzle = isPuzzleLever(pointOfInterest);
        logPuzzleLever("Pull " .. pointOfInterest:getName() .. " (id " .. tostring(pointOfInterest:getId()) .. "), puzzle lever: " .. tostring(LeverPull.puzzle));

        -- A lever may only be pulled once per run. The flag lives in the global values, so it
        -- survives a scene change and is cleared again by startNewRun() after a death.
        if (false == LeverPull.puzzle and true == isLeverPulled(pointOfInterest)) then
            say("I already pulled that one.");
            do return end;
        end
        
        pointOfInterest:getSimpleSoundComponent():setActivated(true);

        -- The lever swings towards the player: he looks at it, so the side is the opposite of the lever seen from him. See swingLever in init.lua.
        LeverPull.swingSign = getFacingSign() * LEVER_PULL_DIRECTION;
        if (false == LeverPull.puzzle) then
            setLeverPulled(pointOfInterest, LeverPull.swingSign);
        end
        playerController:setInteractionGameObject(pointOfInterest);
        playerController:requestState("LeverState");
        setUiMode(false);
        do return end;
    end

    if (actionName == "unlock") then
        local lock = CLICK2POINT_LOCKS[pointOfInterest:getTagName()];

        if (true == isLockOpened(pointOfInterest)) then
            say("It is open already.");
            do return end;
        end

        if (selectedResourceName ~= lock.item) then
            say("I need the right key for this. And I should pick it in the inventory first.");
            do return end;
        end

        -- The key is used up. Everything that carries the lock's reference id - the gate, its slider
        -- actuator, its sound - is switched on, exactly like a pulled lever does it.
        --inventoryComponent:removeQuantity(lock.item, 1);
        selectedResourceName = "";
        AppStateManager:getGameObjectController():activateGameObjectComponentsFromReferenceId(pointOfInterest:getReferenceId(), true);
        -- A trapdoor (Level15) falls open now: its hinge gets open limits (its components have ReferenceId 0, nothing above touches them).
        openLockHinge(pointOfInterest);
        -- For the mysteries of the level (LEVEL_MYSTERIES), e.g. Level6: the yellow door and the heart behind it.
        setLockOpened(pointOfInterest);

        say(lock.speech);
        padFocusComponent:refreshFocusTargets();
        leaveUiModeAfterJumpRelease();
        do return end;
    end

    if (actionName == "takeItem") then
        -- The player bends down first, the item is taken in the middle of it, see PickupState.
        setUiMode(false);
        startPickup(pointOfInterest, takeItem);
        do return end;
    end

    if (actionName == "takeEnergy") then
        setUiMode(false);
        startPickup(pointOfInterest, takeEnergyPointOfInterest);
        do return end;
    end

    -- A scroll of mindfulness: only the monk (golden Buddha) takes it, see MONK.scrollRefusedLines.
    if (actionName == "takeMindfulness") then
        if (false == isWorldFlagSet(ABILITY_MONK)) then
            sayLines(MONK.scrollRefusedLines);
            do return end;
        end
        setUiMode(false);
        startPickup(pointOfInterest, takeEnergyPointOfInterest);
        do return end;
    end

    if (actionName == "save") then
        -- Not setUiMode(false): with the gamepad 'Use' is confirmed with A, the player would jump at once.
        leaveUiModeAfterJumpRelease();

        -- Never write a save game while testing in the editor.
        if (false == Core:isGame()) then
            say("Saving only works in the real game.");
            do return end;
        end

        if (nil ~= SaveRequest.savepoint or SaveRequest.cooldown > 0) then
            say("Already saved. The stone will not forget me that fast.");
            do return end;
        end

        -- A save point that is still being built (SavepointLock in init.lua).
        if (nil ~= SavepointLock and true == SavepointLock[pointOfInterest:getName()]) then
            say(SAVEPOINT_LOCKED_LINE);
            do return end;
        end

        playSaveEffects(pointOfInterest);
        say("Saved. Carved in stone.");

        -- Saving refills the energy. Before the save request, so the save game gets the full energy too.
        setEnergy(getMaxEnergy(getLevel()));

        SaveRequest.savepoint = pointOfInterest;
        SaveRequest.timer = SaveRequest.DELAY;
        SaveRequest.cooldown = SaveRequest.COOLDOWN;
        do return end;
    end

    if (actionName == "readPlate") then
        setUiMode(false);
        startReading(pointOfInterest);
        do return end;
    end

    if (actionName == "talkToNpc") then
        -- Some NPCs show a cutscene before their first talk (CUTSCENES_BEFORE_TALK in init.lua). The NPC then talks once the
        -- cutscene is over, see updateCutsceneReturn.
        if (true == startCutsceneBeforeTalk(pointOfInterest)) then
            setUiMode(false);
            do return end;
        end
        startNpcTalk(pointOfInterest);
        setUiMode(false);
        do return end;
    end

    -- Luizius' day/night machine in Level39 (Level39/DarkMachine.lua, DARK_MACHINE in init.lua). Its script says what Lax says.
    if (actionName == "useDarkMachine") then
        setUiMode(false);
        if (nil ~= _G.onDarkMachineUse) then
            _G.onDarkMachineUse(pointOfInterest);
        end
        do return end;
    end

    -- Agathe's wheel riddle in Level40 (Level40/WheelPuzzle.lua, WHEEL_PUZZLES in init.lua): a wheel or the chest. Its script says what Lax says.
    if (actionName == "useWheelPuzzle") then
        -- Not setUiMode(false): 'Use' is confirmed with A (JUMP), Lax jumped at the chest. Locked until A is released.
        leaveUiModeAfterJumpRelease();
        if (nil ~= _G.onWheelPuzzleUse) then
            _G.onWheelPuzzleUse(pointOfInterest);
        end
        do return end;
    end

    if (actionName == "useTeleporter") then
        setUiMode(false);
        useTeleporter(pointOfInterest);
        do return end;
    end

    -- The crystal podest and the sun wheel of the pyramid, see PyramidPuzzle.lua.
    if (true == handlePyramidAction(actionName)) then
        do return end;
    end

    if (actionName == "playPiano") then
        if (false == PlayerPiano.isPlayable()) then
            say("Some keys are missing. No music today.");
            do return end;
        end
        -- Without the sheet music (SheetMusicItem used on the piano, see placeSheetMusic) it stays silent.
        if (false == isPianoSheetPlaced()) then
            sayLines(PIANO.noSheetLines);
            do return end;
        end
        setUiMode(false);
        playerController:requestState("PianoState");
        do return end;
    end

    -- 'Look' at the lightning bolt: with the amulet of perception Lax wonders whether to take it later (PERCEPTION_HINTS).
    if (actionName == "lookLevelUp") then
        if (true == isWorldFlagSet(ABILITY_PERCEPTION)) then
            sayLines(PERCEPTION_HINTS.LevelUp);
        else
            sayLines(CLICK2POINT_INTERACTIONS.LevelUp.Look.defaultLines);
        end
        do return end;
    end

    -- Flowers out of the inventory for Agathe (CLICK2POINT_USE_ITEM.Agathe, AGATHE_LEVEL36): she thanks him and tells her second riddle.
    if (actionName == "giveAgatheFlowers") then
        setUiMode(false);
        local c = AGATHE_LEVEL36;
        if (nil == c or c.sceneName ~= Core:getSceneName() or true == isWorldFlagSet(c.flowersFlag)) then
            say(c.wrongPlaceSpeech);
            do return end;
        end
        inventoryComponent:removeQuantity(c.flowerResource, 1);
        -- The remembered quantity too, otherwise the next scene would bring the flowers back, see restoreInventory in init.lua.
        rememberInventoryItem(c.flowerResource, -1);
        setWorldFlag(c.flowersFlag);
        -- Lax gives them (giveLine), then AgatheLevel36.lua runs the exchange (getAgatheLevel36ThanksDialog: she thanks him, he asks for a
        -- Valentine's present, she has a riddle). The player stands still meanwhile: TalkState with her as the partner, her script holds
        -- him with holdTalk for every further line.
        local agatheBubble = pointOfInterest:getSpeechBubbleComponent();
        if (nil ~= agatheBubble) then
            agatheBubble:setActivated(false);
        end
        Talking.npcId = pointOfInterest:getId();
        Talking.talkNpcId = pointOfInterest:getId();
        if (true == playerController:isInState("WalkingStateJumpNRun")) then
            Talking.duration = speechDurationFor(c.giveLine) + Talking.END_GRACE;
            playerController:requestState("TalkState");
        end
        say(c.giveLine);
        if (nil ~= _G.startAgatheLevel36Thanks) then
            _G.startAgatheLevel36Thanks();
        end
        do return end;
    end

    -- The sheet music out of the inventory on the piano (CLICK2POINT_USE_ITEM.Piano): from now on it can be played.
    if (actionName == "placeSheetMusic") then
        setUiMode(false);
        placePianoSheet();
        do return end;
    end

    if (actionName == "openChest") then
        if (true == isGeocacheOpened(Core:getSceneName())) then
            say("It is open already.");
            do return end;
        end
        -- The number pad, see startCodeLock and NumpadState.
        setUiMode(false);
        startCodeLock(pointOfInterest);
        do return end;
    end

    if (actionName == "carryObject") then
        if (false == isWorldFlagSet(ABILITY_CARRY)) then
            say(CARRY.noAbilitySpeech);
            do return end;
        end
        if (true == isCarrying()) then
            say(CARRY.handsFullSpeech);
            do return end;
        end
        -- The player bends down, the object is hung on the hand in the middle of it, see attachCarriedObject.
        setUiMode(false);
        startPickup(pointOfInterest, attachCarriedObject);
        do return end;
    end

    -- TODO (Content): every new action of CLICK2POINT_INTERACTIONS / CLICK2POINT_USE_ITEM (init.lua) needs its branch here. Pattern:
    -- if (actionName == "<myAction>") then
    --     setUiMode(false);
    --     say("<What Lax says>");
    --     AppStateManager:getGameObjectController():activateGameObjectComponentsFromReferenceId(pointOfInterest:getReferenceId(), true);
    --     do return end;
    -- end
end

        -- The line belongs to the NPC, so it comes out of ITS speech bubble, not the player's.
        -- restartSequence: setActivated alone does not start the captions again, so the second talk would show nothing.
function startNpcTalk(npc)
    local npcSpeechBubble = npc:getSpeechBubbleComponent();
    if (nil == npcSpeechBubble) then
        do return end;
    end

    -- Whatever the player said last (e.g. before the cutscene) goes away, the NPC has the word now.
    if (nil ~= speechBubbleComponent) then
        speechBubbleComponent:setActivated(false);
    end
    Talking.npcId = npc:getId();
    Talking.talkNpcId = npc:getId();

    npcSpeechBubble:restartSequence();
    npcSpeechBubble:setActivated(true);

    -- The player stands still while the NPC talks. Formerly nothing locked him: the 'talk' lock, which EmmaLevel5.lua
    -- releases, was never set. Only from the walking state, a talk after a cutscene must not end e.g. a ragdoll.
    if (true == playerController:isInState("WalkingStateJumpNRun")) then
        Talking.duration = getSpeechSequenceTime(npcSpeechBubble) + Talking.END_GRACE;
        playerController:requestState("TalkState");
    end
end

---------------------------------------------------------------------------------------------------
-- Cutscenes before a talk (e.g. BehindTheScenesLevel5State before the first talk to Emma in Level5)
---------------------------------------------------------------------------------------------------

-- The cutscene state is pushed on top of the GameState, this script is only paused meanwhile. Session.cutsceneState:
--   nil         no cutscene
--   "pending"   pushAppState was called, the state is not there yet
--   "running"   set by the cutscene script in connect
--   "done"      set by the cutscene script in disconnect (also when skipped)
--   "returning" the GameState runs again, the NPC talks after CUTSCENE_TALK_DELAY
-- The update of this script runs again only, when the cutscene state is gone. So "running" counts as over too, should the
-- disconnect of the cutscene script not have come through.
CUTSCENE_TALK_DELAY = 1.2;
-- Should the state not come within this time, the NPC talks without the cutscene.
CUTSCENE_PUSH_TIMEOUT = 3.0;

-- Pushes the cutscene of the NPC, if it has one that did not run yet in this run. Returns true, if the NPC must not talk now.
function startCutsceneBeforeTalk(npc)
    if (nil == CUTSCENES_BEFORE_TALK or false == Core:isGame()) then
        return false;
    end

    local cutscene = CUTSCENES_BEFORE_TALK[npc:getName()];
    if (nil == cutscene or true == isWorldFlagSet(cutscene.flag)) then
        return false;
    end

    -- Already on its way (the verb was clicked twice)
    if (nil ~= Session.cutsceneState) then
        return true;
    end

    Session.cutsceneState = "pending";
    Session.cutsceneTimer = 0;
    Session.cutsceneTalkNpcId = npc:getId();

    if (false == AppStateManager:pushAppState(cutscene.state)) then
        log("[PrehistoricLax] Cutscene state '" .. cutscene.state .. "' could not be pushed, the NPC talks without it.");
        Session.cutsceneState = nil;
        return false;
    end

    setWorldFlag(cutscene.flag);
    return true;
end

function finishCutsceneBeforeTalk()
    local npcId = Session.cutsceneTalkNpcId;
    Session.cutsceneState = nil;
    Session.cutsceneTalkNpcId = nil;
    Session.cutsceneTimer = 0;

    if (nil == npcId) then
        do return end;
    end

    local npc = AppStateManager:getGameObjectController():getGameObjectFromId(npcId);
    if (nil ~= npc) then
        startNpcTalk(npc);
    end
end

function updateCutsceneReturn(dt)
    local state = Session.cutsceneState;
    if (nil == state) then
        do return end;
    end

    Session.cutsceneTimer = Session.cutsceneTimer + dt;

    if ("pending" == state) then
        if (Session.cutsceneTimer < CUTSCENE_PUSH_TIMEOUT) then
            do return end;
        end
    elseif ("returning" ~= state) then
        -- The GameState runs again and fades in (AppState::resume), the NPC waits a moment.
        Session.cutsceneState = "returning";
        Session.cutsceneTimer = 0;
        do return end;
    elseif (Session.cutsceneTimer < CUTSCENE_TALK_DELAY) then
        do return end;
    end

    finishCutsceneBeforeTalk();
end

-- The item picked in the inventory, used at the point of interest with the given TagName. Returns false, if this pair has no
-- entry in CLICK2POINT_USE_ITEM - then nothing happened and 'Use' does what it always does there.
function useSelectedItem(tagName)
    if ("" == selectedResourceName or nil == CLICK2POINT_USE_ITEM) then
        return false;
    end

    local uses = CLICK2POINT_USE_ITEM[tagName];
    if (nil == uses) then
        return false;
    end

    local entry = uses[selectedResourceName];
    if (nil == entry) then
        return false;
    end

    local resourceName = selectedResourceName;
    selectedResourceName = "";

    if (true == entry.consume) then
        inventoryComponent:removeQuantity(resourceName, 1);
        -- The remembered quantity too, otherwise the next scene would bring the item back, see restoreInventory in init.lua.
        rememberInventoryItem(resourceName, -1);
    end

    if (nil ~= entry.speech) then
        say(entry.speech);
    end

    if (nil ~= entry.action) then
        performAction(entry.action, currentPointOfInterest);
    end

    setUiMode(false);
    return true;
end

-- 'Use' with an item picked in the inventory, that works on the player himself (CLICK2POINT_USE_ON_SELF in init.lua), e.g. the diving goggles.
-- A target in front of him with an own entry for this item in CLICK2POINT_USE_ITEM wins. The item stays in the inventory.
function useSelectedItemOnSelf()
    if ("" == selectedResourceName or nil == CLICK2POINT_USE_ON_SELF) then
        return false;
    end

    local entry = CLICK2POINT_USE_ON_SELF[selectedResourceName];
    if (nil == entry) then
        return false;
    end

    -- Locked by a scene (lockItems in init.lua, e.g. the stampede of Level42): he only says why.
    if (nil ~= ItemLock and nil ~= ItemLock.lines) then
        selectedResourceName = "";
        say(randomLine(ItemLock.lines));
        leaveUiModeAfterJumpRelease();
        return true;
    end

    if (nil ~= currentPointOfInterest) then
        local uses = CLICK2POINT_USE_ITEM[getInteractionTag(currentPointOfInterest)];
        if (nil ~= uses and nil ~= uses[selectedResourceName]) then
            return false;
        end
    end

    selectedResourceName = "";
    -- A weapon into the hand or away again (WEAPONS in init.lua).
    if (nil ~= entry.weapon) then
        equipWeapon(entry.weapon);
    else
        performAction(entry.action, nil);
    end
    -- Not setUiMode(false): 'Use' is confirmed with A (JUMP), the player would jump at once. He stays locked until A is released.
    leaveUiModeAfterJumpRelease();
    return true;
end

-- An item picked in the inventory, that the player uses on himself (CLICK2POINT_USE_ON_SELF in init.lua), is used at once - as if
-- 'Use' was clicked right after it. Not while carrying (there 'Use' puts down) and not while ragdolling or walking through a portal.
-- A target in front of him with an own entry for this item in CLICK2POINT_USE_ITEM wins (useSelectedItemOnSelf returns false): then
-- the item stays picked for 'Use' at the target, as before.
function useInventoryItemAtOnce()
    if (nil == CLICK2POINT_USE_ON_SELF or nil == CLICK2POINT_USE_ON_SELF[selectedResourceName]) then
        return false;
    end
    if (false == playerController:isInState("WalkingStateJumpNRun") or true == isCarrying()) then
        return false;
    end
    currentPointOfInterest = findPointOfInterestForVerb("Use");
    return useSelectedItemOnSelf();
end

-- One of the verb buttons was clicked - with the mouse or, through the pad focus, with the
-- gamepad. For MyGUI both are the same click.
function handleVerb(verb)
    verbDiag("handleVerb " .. verb);
    -- Not while the player is lying in the ragdoll, walking through a portal or pulling a lever, and not in Emma's lesson (Level42).
    if (false == playerController:isInState("WalkingStateJumpNRun") or true == isKarateLesson()) then
        do return end;
    end

    -- Several points of interest in reach (the plate next to the save point): the one where the verb does something.
    currentPointOfInterest = findPointOfInterestForVerb(verb);

    -- 'Use' while carrying, with nothing else to use there (or in front of another object to carry, crate or pumpkin): the object is put down.
    if (verb == "Use" and true == isCarrying()) then
        if (nil == currentPointOfInterest or false == supportsVerb(currentPointOfInterest, verb) or "Object" == currentPointOfInterest:getCategory()) then
            putDownCarriedObject();
            leaveUiModeAfterJumpRelease();
            do return end;
        end
    end

    -- 'Use' with an item on the player himself, e.g. the diving goggles (CLICK2POINT_USE_ON_SELF in init.lua).
    if (verb == "Use" and true == useSelectedItemOnSelf()) then
        do return end;
    end

    -- Nothing in front of the player. 'Talk' then means talking to himself, 'Look' looking around, everything else is a
    -- plain refusal.
    if (currentPointOfInterest == nil) then
        if (verb == "Talk") then
            say(randomLine(CLICK2POINT_TALK_LINES));
        elseif (verb == "Look") then
            local enemyLines = findLookHeavyBrickLines() or findLookSceneryLines() or findLookEnemyLines();
            if (nil ~= enemyLines) then
                sayLines(enemyLines);
            else
                say(randomLine(CLICK2POINT_LOOK_LINES));
            end
        else
            say(randomLine(CLICK2POINT_REFUSALS[verb]));
        end
        do return end;
    end

    -- An item without a TagName (e.g. the speed shoes in Level5) is still something to pick up, if it carries an
    -- InventoryItemComponent. Save points are found by their names, see collectPointsOfInterest.
    local tagName = getInteractionTag(currentPointOfInterest);

    -- 'Use' with an item that was picked in the inventory, e.g. the flower with Emma (CLICK2POINT_USE_ITEM in init.lua). Only, if
    -- there is an entry for this pair - otherwise 'Use' works as always (a key on a lock goes through the 'unlock' action).
    if (verb == "Use" and true == useSelectedItem(tagName)) then
        do return end;
    end

    -- 'Look' with a text of its own for this game object (LOOK_TEXTS in init.lua), e.g. the speed shoes.
    if (verb == "Look") then
        local lookText = LOOK_TEXTS[currentPointOfInterest:getName()];
        if (nil ~= lookText) then
            sayLines(lookText);
            do return end;
        end
    end

    local interactions = CLICK2POINT_INTERACTIONS[tagName];
    if (interactions == nil) then
        say(randomLine(CLICK2POINT_REFUSALS[verb]));
        do return end;
    end

    local entry = interactions[verb];
    if (entry == nil) then
        say(randomLine(CLICK2POINT_REFUSALS[verb]));
        do return end;
    end

    if (entry.speech ~= nil) then
        say(entry.speech);
        do return end;
    end

    if (entry.lines ~= nil) then
        sayLines(entry.lines);
        do return end;
    end

    performAction(entry.action, currentPointOfInterest);
end

-- Switches the gamepad navigation of the status bar. While it runs the player stands still, because
-- the focus steps with the same UP / DOWN / LEFT / RIGHT actions he walks with.
function setUiMode(active)
    verbDiag("setUiMode " .. tostring(active) .. " (was " .. tostring(isUiModeActive) .. ")");
    isUiModeActive = active;
    UiRelease.waitForJumpRelease = false;
    playerController:lockMovement("ui", active);
    padFocusComponent:setActivated(active);
end

-- Like setUiMode(false), but if the jump button (gamepad A) is still down, the player stays locked until it is released, see UiRelease.
function leaveUiModeAfterJumpRelease()
    if (false == inputDeviceComponent:isActionDown(NOWA_A_JUMP)) then
        setUiMode(false);
        do return end;
    end

    isUiModeActive = false;
    padFocusComponent:setActivated(false);
    -- The "ui" lock stays, updateUiRelease takes it away.
    UiRelease.waitForJumpRelease = true;
end

function updateUiRelease()
    if (false == UiRelease.waitForJumpRelease) then
        do return end;
    end

    if (false == inputDeviceComponent:isActionDown(NOWA_A_JUMP)) then
        UiRelease.waitForJumpRelease = false;
        playerController:lockMovement("ui", false);
    end
end

---------------------------------------------------------------------------------------------------

-- Parts of PrehistoricLax["connect"] moved into own functions: Lua 5.1 allows at most 60 upvalues (outside
-- locals used) per function, and connect plus its callbacks had crossed that limit.
    
-- Binds the attributes and the HUD widgets of the main game object and shows the current values.
function bindAttributesAndHud()
    -- The player's attributes live in Lua (Session.playerAttributes, see getPlayerAttribute in init.lua), no AttributesComponent anymore.
    -- Each one has getValueNumber / setValueNumber like the Variant of the component before. The HUD shows these values.
    energy = getPlayerAttribute("Energy");
    strength = getPlayerAttribute("Strength");
    experience = getPlayerAttribute("Experience");
    ascension = getPlayerAttribute("Ascension");
    level = getPlayerAttribute("Level");
    coins = getPlayerAttribute("Coins");
    killedEnemies = getPlayerAttribute("KilledEnemies");

    energyProgress = mainGameObject:getMyGUIProgressBarComponentFromName("EnergyProgress");
    energyTrailProgress = mainGameObject:getMyGUIProgressBarComponentFromName("EnergyTrailProgress");
    energyValueText = mainGameObject:getMyGUITextComponentFromName("EnergyValue");
    takenEnergyItems = {};
    -- 0, so the first setEnergy (in updateHud below) takes the heal path and puts the trail in place.
    energyTrailPercent = 0;
    energyTrailDelay = 0;
    strengthText = mainGameObject:getMyGUITextComponentFromName("Strength");
    levelText = mainGameObject:getMyGUITextComponentFromName("Level");
    experienceText = mainGameObject:getMyGUITextComponentFromName("Experience");
    coinsText = mainGameObject:getMyGUITextComponentFromName("Coins");
    killedEnemiesText = mainGameObject:getMyGUITextComponentFromName("KilledEnemies");
    PlayTimeHud.text = mainGameObject:getMyGUITextComponentFromName("PlayTime");
    PlayTimeHud.shownSeconds = -1;
    WalkedDistance.lastPosition = nil;

    -- The running game keeps its values. A new run, a loaded save game or a test start in the editor puts them in place, see init.lua.
    pullPlayerAttributesFromProgress();

    -- The experience counts in total. An older save game with the experience within the level is converted, see init.lua.
    experience:setValueNumber(toTotalExperience(getLevel(), experience:getValueNumber()));
    -- The needed experience always follows the formula in init.lua, also for a saved game made
    -- with other balancing values.
    ascension:setValueNumber(getTotalExperienceForLevel(getLevel()));
    updateHud();
end

-- Fresh combat state for a (re)loaded level.
function resetCombatState()
    isAttacking = false;
    attackTime = 0;
    attackHitActive = false;
    isHeavyAttack = false;
    useKeyWasDown = false;
    isInvulnerable = false;
    isRespawning = false;
    invulnerableTimer = 0;
    blinkTimer = 0;
    playerBlinkVisible = true;
    dangerShakeTimer = 0;
    dangerContactActive = false;
    dangerContactTimer = 0;
    dangerContactPosition = nil;
    resetEnemyCombat();
    deadEnemies = {};
    resetProjectileHits();
end

---------------------------------------------------------------------------------------------------

PrehistoricLax = {}

PrehistoricLax["connect"] = function(gameObject)
    PointerManager:showMouse(false);
    -- Comments of the last scene, which waited for a creature to come close, are dropped.
    pendingFirstEncounters = {};
    startLevelEntrySpeech();
    prehistoricLax = AppStateManager:getGameObjectController():castGameObject(gameObject);
    -- Sets the camera id for the camera behavior
    local cameraGameObject = AppStateManager:getGameObjectController():getGameObjectFromName("GameCamera");
    prehistoricLax:getCameraBehaviorComponent():setCameraGameObjectId(cameraGameObject:getId());

    mainGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(MAIN_GAMEOBJECT_ID);

    cameraComponent = cameraGameObject:getCameraComponent();
    -- Important: Camera switch
    cameraComponent:setActivated(true);
    
    followCamera2DComponent = prehistoricLax:getCameraBehaviorFollow2DComponent();
    -- Hit feedback: every hit enemy (and Lax) flashes up white, see flashOnHit. nil if Lax has no HitFlashComponent (global.scene).
    playerHitFlash = prehistoricLax:getHitFlashComponent();

    -- Reset the camera's own runtime state. The zoom and the zones live on the behavior, not in
    -- the scene file, so a reloaded level would otherwise start out with whatever zoom the last
    -- run left behind and with the zones of a room that no longer exists.
    -- The detail camera stays on in the next level, see cameraBaseZoom.
    followCamera2DComponent:setZoom(cameraBaseZoom(), 0.0);
    followCamera2DComponent:clearCameraZones();
    -- The 2D the player switched on with the camera key stays on in the next level (see updateCameraModeKey).
    followCamera2DComponent:setForcedOrthographic(true == Session.cameraOrthographic);
    
    AppStateManager:getGameObjectController():activatePlayerController(true, prehistoricLax:getId(), true);

    areaOfInterestComponent = prehistoricLax:getAreaOfInterestComponent();
    
    -- Own function, see bindAttributesAndHud: connect may only use 60 outside locals (Lua 5.1 upvalue limit).
    bindAttributesAndHud();
    
    playerController = prehistoricLax:getPlayerControllerJumpNRunComponent();
    animationBlender = playerController:getAnimationBlender();
    hitParticle = prehistoricLax:getParticleFxComponentFromName("HitParticle");

    initSpeedWind();
    initFootSlope();
    moneySound = prehistoricLax:getSimpleSoundComponentFromName("Money");
    initDragSound();
    hurtSound = prehistoricLax:getSimpleSoundComponentFromName("Hurt");
    dieSound = prehistoricLax:getSimpleSoundComponentFromName("Die");

    -- Abilities that have been unlocked during the game
    applyAbilities(prehistoricLax);

    resetCombatState();

    -- The punch runs at its own speed and weighting.
    animationBlender:setOverlaySpeed(ATTACK_SPEED);
    animationBlender:setOverlayInfluence(ATTACK_CHAIN_INFLUENCE, ATTACK_BODY_INFLUENCE);

    if (true == ATTACK_DEBUG) then
        animationBlender:setDebugLog(true);
    end

    -----------------------------------------------------------------------------------------
    -- Extra animations
    --
    -- The component registers the 14 locomotion clips from its own attributes. Everything a
    -- custom state needs on top is registered here.
    -----------------------------------------------------------------------------------------
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Boy 1 Idle");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, "Boy 1 Idle Turn Left");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_3, "Boy 1 Idle Turn Right");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, "Boy 1 Walk");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_SOUTH, "Boy 1 Walk Backwards");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_WEST, "Boy 1 Walk Turn Left");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_EAST, "Boy 1 Walk Turn Right");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_START, "Boy 1 Jump Up");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_WALK, "Boy 1 Jump Up");
    animationBlender:registerAnimation(AnimationBlender.ANIM_HIGH_JUMP_END, "Boy 1 Get Up");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_END, "Boy 1 Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Boy 1 Damage");
    animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, "Boy 1 Run");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, "Boy 1 Punch");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_2, "Boy 1 Heavy Kick");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_3, "Boy 1 Light Kick");
    -- The heavy blow of the black belt, see startAttack.
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_4, "Boy 1 Punch 2");
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Boy 1 Damage");
    animationBlender:registerAnimation(AnimationBlender.ANIM_PICKUP_1, "Boy 1 Idle Pick Up Item");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ACTION_1, "Boy 1 Pass Out");
    animationBlender:registerAnimation(AnimationBlender.ANIM_NO_IDEA, "Boy 1 Look Side");
    animationBlender:registerAnimation(AnimationBlender.ANIM_SALTO, "Boy 1 Air Flip");
    animationBlender:registerAnimation(AnimationBlender.ANIM_DUCK, "Boy 1 Idle Pick Up Item");
    -- Bending over to vomit after the teleport trip (PlayerTeleport.lua), made by deck_fixes create_vomit_action.py. Only registered if the
    -- skeleton has the clip: an unknown clip name lets Ogre throw on the first blend. Without it he stands idle while he vomits.
    local clipNames = animationBlender:getAllAvailableAnimationNames(true);
    for key, clipName in pairs(clipNames) do
        if ("Boy 1 Vomit" == clipName) then
            animationBlender:registerAnimation(AnimationBlender.ANIM_ACTION_2, "Boy 1 Vomit");
        end
        -- Turning a big wheel with both arms (DarkMachine in Level39, WheelState) and waving. Without them he stands idle.
        if ("Boy 1 Turn Wheel" == clipName) then
            animationBlender:registerAnimation(AnimationBlender.ANIM_ACTION_3, "Boy 1 Turn Wheel");
            WheelTurn.hasClip = true;
        end
        if ("Boy 1 Wave" == clipName) then
            animationBlender:registerAnimation(AnimationBlender.ANIM_GREETINGS, "Boy 1 Wave");
        end
        -- The directional swings (Blender script create_lax_directional_swings.py), see DIRECTIONAL_SWING. Without them the normal swing.
        -- The name may carry a Blender suffix (e.g. "Boy 1 Swing Up.001"), so only its beginning is compared.
        if (false == DirectionalSwing.hasUp and DIRECTIONAL_SWING.upClip == string.sub(clipName, 1, string.len(DIRECTIONAL_SWING.upClip))) then
            animationBlender:registerAnimation(AnimationBlender.ANIM_SLICE_VERTICAL, clipName);
            DirectionalSwing.hasUp = true;
        end
        if (false == DirectionalSwing.hasDown and DIRECTIONAL_SWING.downClip == string.sub(clipName, 1, string.len(DIRECTIONAL_SWING.downClip))) then
            animationBlender:registerAnimation(AnimationBlender.ANIM_SLICE_HORIZONTAL, clipName);
            DirectionalSwing.hasDown = true;
        end
        -- Boredom (BoredState, BOREDOM.acts in init.lua): looking back and the fight stance.
        if ("Boy 1 Look Back" == clipName) then
            animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_4, "Boy 1 Look Back");
        end
        if ("Boy 1 Fight Stance" == clipName) then
            animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_5, "Boy 1 Fight Stance");
        end
    end
    
    -----------------------------------------------------------------------------------------
    -- State setup
    --
    -- The walking state is C++ and already registered by the component. Everything below is
    -- authored here in lua and only made ADDRESSABLE - registerLuaState does not switch.
    -- The attack is NOT a state, it is an overlay, see the block at the top.
    -----------------------------------------------------------------------------------------
    playerController:registerLuaState("RagDollState", RagDollState);
    playerController:registerLuaState("PortalState", PortalState);
    playerController:registerLuaState("KnockbackState", KnockbackState);
    playerController:registerLuaState("LeverState", LeverState);
    playerController:registerLuaState("PickupState", PickupState);
    playerController:registerLuaState("ReadState", ReadState);
    playerController:registerLuaState("TalkState", TalkState);
    playerController:registerLuaState("MapState", MapState);
    playerController:registerLuaState("NumpadState", NumpadState);
    playerController:registerLuaState("PianoState", PianoState);
    playerController:registerLuaState("TeleportState", TeleportState);
    playerController:registerLuaState("DialState", DialState);
    playerController:registerLuaState("ShopState", ShopState);
    playerController:registerLuaState("SpinState", SpinState);
    playerController:registerLuaState("VictoryState", VictoryState);
    playerController:registerLuaState("WheelState", WheelState);
    playerController:registerLuaState("BoredState", BoredState);

    playerController:reactOnStateChanged(function(oldStateName, newStateName)
        log("[PrehistoricLax] State: " .. oldStateName .. " -> " .. newStateName);
    end);

    -----------------------------------------------------------------------------------------
    -- Action key
    --
    -- C++ only reports WHAT is in front of the player on the rising edge of the key. What
    -- that object is - a lever, a portal, nothing at all - is decided here.
    -----------------------------------------------------------------------------------------
    playerController:setActionKey(NOWA_A_ATTACK_1);

    -----------------------------------------------------------------------------------------
    -- Click2Point: verb buttons, inventory and speech bubble
    -----------------------------------------------------------------------------------------
    speechBubbleComponent = prehistoricLax:getSpeechBubbleComponent();
    speechBubbleComponent:setActivated(false);
    inputDeviceComponent = prehistoricLax:getInputDeviceComponent();
    inventoryComponent = mainGameObject:getMyGUIItemBoxComponent();
    -- global.scene brings an empty inventory with every scene, so the coins and the taken items are put back.
    restoreInventory(inventoryComponent, coins:getValueNumber());
    padFocusComponent = mainGameObject:getMyGUIPadFocusComponent();
    initMapView();
    initBubbleMap();
    initCarry();
    initPiano();
    initTeleport();
    initShop();
    initHelmetLamp();
    initLuckyStar();
    resetKarate();
    initBomb();
    initWeapons();
    initPyramidPuzzle();
    initLeverPuzzle();
    initSlideShoes();
    -- Debug switch: true shows the collision hulls of all enemies of the level (see showEnemyCollisionHulls in init.lua).
    showEnemyCollisionHulls(false);
    initLava();
    initDiving();
    
    -- orientate to given camera always
    speechBubbleComponent:setOrientationTargetId(cameraGameObject:getId());

    -- One handler for all verb buttons. The verb is the button name without the "Button" ending, so
    -- a new verb needs nothing but a button and an entry in CLICK2POINT.verbs.
    verbButtons = {};
    for i = 1, #CLICK2POINT.verbs do
        local verb = CLICK2POINT.verbs[i];
        local button = mainGameObject:getMyGUIButtonComponentFromName(verb .. "Button");

        -- On the Steam Deck the tap opens the big verb buttons first, see VerbPopup.
        button:reactOnMouseButtonClick(function(caption)
            onVerbButtonClicked(verb);
        end);

        verbButtons[verb] = button;
    end

    -- The big verb buttons for the finger, see VerbPopup.
    initVerbPopup();

    -- Picking an item in the inventory. It is remembered until it is used or another one is picked -
    -- that is the 'key on the lock' flow: click the key, then click Use at the lock.
    -- What the player uses on himself (bomb, diving goggles, helmet lamp, lucky star, energy tank, weapons;
    -- CLICK2POINT_USE_ON_SELF in init.lua) is used at once, without 'Use': the bomb is in his hand right away.
    inventoryComponent:reactOnMouseButtonClick(function(resourceName, gameObjectId, buttonId)
        selectedResourceName = resourceName;

        if (resourceName == "") then
            do return end;
        end

        if (true == useInventoryItemAtOnce()) then
            do return end;
        end

        say(tr("Picked:") .. " " .. tr(resourceName));
    end);

    padFocusComponent:reactOnFocusChanged(function(gameObjectId, slotIndex)
        -- Only interesting while building this up: shows that the navigation really walks.
        log("[PrehistoricLax] UI focus: gameObjectId: " .. gameObjectId .. " slotIndex: " .. toString(slotIndex));
    end);

    selectedResourceName = "";
    currentPointOfInterest = nil;
    isUiModeActive = false;
    uiKeyWasDown = false;
    collectPointsOfInterest();

    playerController:reactOnActionPressed(function(otherGameObject)
        if (otherGameObject == nil) then
            log("[PrehistoricLax] Action pressed - nothing in front of the player");
        else
            otherGameObject = AppStateManager:getGameObjectController():castGameObject(otherGameObject);
            log("[PrehistoricLax] Action pressed on: " .. otherGameObject:getName() .. " category: " .. otherGameObject:getCategory() .. " tag: '" .. otherGameObject:getTagName() .. "'");
        end
    
        -- No swinging while ragdolling or walking through a portal.
        if (false == playerController:isInState("WalkingStateJumpNRun")) then
            do return end;
        end

        -- Carrying something: the action key throws it, see CARRY.
        if (true == tryThrowCarriedObject()) then
            do return end;
        end

        -- nil simply means: nothing in front of the player. The cast already happened above.
        if (otherGameObject ~= nil) then
            if (otherGameObject:getTagName() == "Portal") then
                playerController:setInteractionGameObject(otherGameObject);
                playerController:requestState("PortalState");
                do return end;
            end

            if (otherGameObject:getTagName() == "Lever") then
                -- The action key is the short way to the same thing the 'Pull' button does, so there
                -- is exactly ONE implementation of pulling a lever.
                performAction("pullLever", otherGameObject);
                do return end;
            end
        end

        -- One swing at a time, and it always finishes. Not into a kick, and not in Emma's lesson (only the kicks count there).
        if (true == isAttacking or true == isKicking() or true == isKarateLesson() or true == isPlayerDazed()) then
            do return end;
        end

        if (nil ~= Grab.enemyId) then
            Grab.swings = Grab.swings + 1;
        end
        startAttack(false, getSwingDirectionFromInput());
    end);

    -----------------------------------------------------------------------------------------
    -- Movement reactions
    -----------------------------------------------------------------------------------------
    playerController:reactOnDirectionChanged(function(oldDirection, newDirection)
        facingDirection = newDirection;
    end);

    playerController:reactOnJump(function(jumpCount)
        -- jumpCount is 1 for the jump off the ground, 2 and up for every air jump.
        if (jumpCount >= 2) then
            prehistoricLax:getParticleFxComponentFromIndex(0):setActivated(true);
        end
        
        prehistoricLax:getParticleFxComponentFromName("WaterParticle"):setActivated(false);
    end);

    playerController:reactOnLand(function(fallTime)
        -- Below half a second it is an ordinary hop.
        if (fallTime > 0.5) then
            prehistoricLax:getParticleFxComponentFromName("DustLand"):setActivated(true);

            -- Scaled by the fall, with the same 0.5 second threshold the dust uses: a hop that
            -- barely qualifies gets almost nothing, a drop of CameraFx.landFullFallTime or more
            -- gets the full jolt. This one effect does more for weight than any animation tweak.
            local landSeverity = math.min(1.0, (fallTime - 0.5) / CameraFx.landFullFallTime);
            followCamera2DComponent:addShake(CameraFx.landShake * landSeverity);
        end
    end);

    -- Attention: formerly DustStep on every speed change, so there was dust all the time while running. Now only
    -- the top speed is noted, the wind itself is switched in updateSpeedWind.
    playerController:reactOnAccelerationChanged(function(tempSpeed, topSpeed)
        onSpeedRampChanged(tempSpeed, topSpeed);
    end);

    -----------------------------------------------------------------------------------------
    -- Pickups
    -----------------------------------------------------------------------------------------
    areaOfInterestComponent:reactOnEnter(function(otherGameObject)
        otherGameObject = AppStateManager:getGameObjectController():castGameObject(otherGameObject);
        if (otherGameObject:getCategory() == "Item") then
            if (otherGameObject:getTagName() == "Coin") then
                local inventoryItem = otherGameObject:getInventoryItemComponent();
                if (inventoryItem ~= nil) then
                    inventoryItem:addQuantityToInventory(mainGameObject:getId(), 1, true);
                    -- Gone for good in this level, see setCoinCollected. Before the delete, the key is built from the name.
                    setCoinCollected(otherGameObject);
                    AppStateManager:getGameObjectController():deleteGameObject(otherGameObject:getId());
                    coins:setValueNumber(coins:getValueNumber() + 1);
                    -- Every coin ever collected, spending does not lower it, see ACHIEVEMENTS in init.lua.
                    addAchievementStat("CoinsCollectedTotal", 1);
                    moneySound:setActivated(true);
                    updateHud();
                end
            end
            -- Attention: the meat (TagName Energy) was formerly taken here by walking into it. Now it is taken with 'Take'
            -- like the life item, see CLICK2POINT_TAKE_ITEM_TAGS and PickupState.
        elseif (otherGameObject:getCategory() == "Enemy") then
            -- Second area (bigger radius): only the comment on the first meeting of a creature kind.
            -- The fight itself is handled by the enemy combat above.
            reactOnFirstEncounter(otherGameObject);
        end
    end);

    -- Sent by main.lua when the enemy's weapon took the last energy away.
    playerDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.PlayerDeadEvent, PrehistoricLax["onPlayerDead"]);
    -- A killed enemy must not attack anymore while its corpse is still lying around, and the kill
    -- gives experience.
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, PrehistoricLax["onEnemyDead"]);
    -- An enemy came within its attack reach.
    enemyNearPlayerListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyNearPlayerEvent, PrehistoricLax["onEnemyNearPlayer"]);
    -- A boss opened or closed its "hit me now" window.
    enemyVulnerableListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyVulnerableEvent, PrehistoricLax["onEnemyVulnerable"]);
    -- The blows of a boss that hits by script (Mammoth.lua: tusk, stomp, charge, buck), see onBossStrike.
    bossStrikeListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.BossStrikeEvent, PrehistoricLax["onBossStrike"]);
    -- A boss fight switches the detail camera off, see onBossFightStartCamera.
    DetailCamera.bossListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.BossFightStartEvent, PrehistoricLax["onBossFightStartCamera"]);
    DetailCamera.keyWasDown = false;
    DetailCamera.holdDone = false;
    -- Every landed blow on an enemy: hit-stop, poise and anti-air (enemy balance), see onEnemyHitForBalance.
    enemyBalance.hitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, PrehistoricLax["onEnemyHitForBalance"]);
    -- A boss fight is won: victory jingle and pose, then the gates, see VictoryState.
    connectBossVictory();
    enemyBalance.poise = {};
    enemyBalance.attackCounts = {};
    passiveEnemies = {};
    
end

PrehistoricLax["disconnect"] = function()
    -- The attributes are not handed over anymore: they live in Lua and go on in the next scene by themselves, see init.lua.

    AppStateManager:getScriptEventManager():removeEventListener(playerDeadListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(enemyNearPlayerListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(enemyVulnerableListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(bossStrikeListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(DetailCamera.bossListenerId);
    DetailCamera.bossListenerId = nil;
    AppStateManager:getScriptEventManager():removeEventListener(enemyBalance.hitListenerId);
    enemyBalance.hitListenerId = nil;
    playerDeadListenerId = nil;
    enemyDeadListenerId = nil;
    enemyNearPlayerListenerId = nil;
    enemyVulnerableListenerId = nil;
    bossStrikeListenerId = nil;

    PointerManager:showMouse(true);
    cameraComponent:setActivated(false);
    prehistoricLax:getSimpleSoundComponentFromName("Money"):setActivated(false);
    prehistoricLax:getSimpleSoundComponentFromName("Hurt"):setActivated(false);
    stopDragSound();

    isAttacking = false;
    attackHitActive = false;
    isHeavyAttack = false;

    -- Make sure the player is not left invisible by the i-frame blink.
    invulnerableTimer = 0;
    setPlayerVisible(true);
    resetEnemyCombat();
    deadEnemies = {};
    passiveEnemies = {};

    -- Hand the camera back in a neutral state, so the next scene does not inherit a death zoom
    -- or the zones of this level.
    followCamera2DComponent:setZoom(1.0, 0.0);
    followCamera2DComponent:clearCameraZones();

    -- Click2Point. The pad focus is switched off explicitly, otherwise the next scene would start
    -- with a locked player and a visible mouse pointer.
    if (true == isUiModeActive or true == UiRelease.waitForJumpRelease) then
        setUiMode(false);
    end
    pointsOfInterest = {};
    resetPerceptionHints();
    currentPointOfInterest = nil;
    selectedResourceName = "";
    verbButtons = {};
    speechBubbleComponent = nil;
    inventoryComponent = nil;
    inputDeviceComponent = nil;
    padFocusComponent = nil;
    -- Before resetMapView, it still needs the exploration map.
    resetBubbleMap();
    resetMapView();
    resetCarry();
    resetPiano();
    resetTeleport();
    resetShop();
    resetLuckyStar();
    resetBossVictory();
    resetHelmetLamp();
    resetBomb();
    resetWeapons();
    resetPyramidPuzzle();
    resetLeverPuzzle();
    resetSlideShoes();
    hideEnemyCollisionHulls();
    resetLava();
    resetDiving();

    resetSpeedWind();
    SaveRequest.savepoint = nil;
    SaveRequest.cooldown = 0;
    Reading.plate = nil;
    Reading.targetOrientation = nil;
    resetFootSlope();
    -- A scene change in the middle of a cutscene return must not let the NPC of the old scene talk in the new one.
    Session.cutsceneState = nil;
    Session.cutsceneTalkNpcId = nil;

    playerController = nil;
    animationBlender = nil;
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame.
---------------------------------------------------------------------------------------------------
PrehistoricLax["update"] = function(dt)
    updatePointOfInterest();
    updatePendingFirstEncounters();
    updateLevelEntrySpeech(dt);

    -- Toggles the gamepad navigation on the rising edge, NOT while the key is held down - otherwise
    -- the mode would switch on and off again in every frame.
    local uiKeyDown = inputDeviceComponent:isActionDown(NOWA_A_INVENTORY);
    if (true == uiKeyDown and false == uiKeyWasDown and false == isKarateLesson() and false == isMapViewOpen() and false == playerController:isInState("NumpadState") and false == playerController:isInState("PianoState")
        and false == playerController:isInState("TeleportState") and false == playerController:isInState("DialState")
        and false == playerController:isInState("ShopState")) then
        setUiMode(false == isUiModeActive);
    end
    uiKeyWasDown = uiKeyDown;

    updateUiRelease();
    updateMapKey();
    updateKarateKeys(dt);
    updateUseKey();
    updateCameraModeKey(dt);
    updateVerbPopup(dt);

    updateEnergyTrail(dt);
    updateHitReaction(dt);
    updateLuckyStar(dt);
    updateHelmetLamp(dt);
    updateEnemyCombat(dt);
    updateAttack(dt);
    updateKick(dt);
    updateEnemyStun(dt);
    updateDaze(dt);
    updateGrab(dt);
    updateKarateBar(dt);
    updateCarry(dt);
    updateBomb(dt);
    updateWeapons(dt);

    if (dangerShakeTimer > 0) then
        dangerShakeTimer = dangerShakeTimer - dt;
    end

    updateDangerContact(dt);
    updateProjectileHits();
    updateDragSound();
    updateSpeedWind();
    updateSaveRequest(dt);
    updateFootSlope();
    updateCutsceneReturn(dt);
    updatePlayTime(dt);
    updateWalkedDistance();
    applyPendingPlayerLevel();
    updateHighscoreAnnouncement(dt);
    updateAchievementAnnouncement(dt);
    updateTeleportArrival();
    updatePyramidPuzzle(dt);
    updateLeverPuzzle(dt);
    updateSlideShoes(dt);
    updatePianoSheet(dt);
    updateMonk(dt);
    updatePerceptionHints();
    updateLavaContact();
    updateDiving(dt);
    updateBubbleMap(dt);
    updateBoredom(dt);
end

-- Projectiles (the eggs of the pterodactyl, the rocks of the mammoth, every profile with isProjectile in init.lua) hurt as soon as they
-- touch the player, also when they only lie on the ground or brush him from the side.
-- Attention: formerly only the ContactOnce of Player | Enemy hurt, and the physics calls it only for an impact above 3 m/s. An egg lying on
-- the ground or a rock that hit his shoulder at a flat angle never hurt. Now the distance is checked every frame. Each projectile hurts once.
-- The originals the SpawnComponents clone (e.g. FallingRock somewhere in the level) are no projectiles, they are skipped.
ProjectileHits = { tagNames = nil, templateIds = nil, hitIds = {} };

function resetProjectileHits()
    ProjectileHits.templateIds = nil;
    ProjectileHits.hitIds = {};
end

function updateProjectileHits()
    if (nil == prehistoricLax) then
        do return end;
    end

    -- The tag names of all projectiles, once.
    if (nil == ProjectileHits.tagNames) then
        ProjectileHits.tagNames = {};
        for tagName, profile in pairs(EnemyProfiles) do
            if (true == profile.isProjectile) then
                ProjectileHits.tagNames[#ProjectileHits.tagNames + 1] = tagName;
            end
        end
    end

    -- The originals of the SpawnComponents of this scene, once per scene.
    if (nil == ProjectileHits.templateIds) then
        ProjectileHits.templateIds = {};
        local spawners = AppStateManager:getGameObjectController():getGameObjectsFromComponent("SpawnComponent");
        if (nil ~= spawners) then
            for key, spawner in pairs(spawners) do
                local spawnerGameObject = AppStateManager:getGameObjectController():castGameObject(spawner);
                local spawnComponent = spawnerGameObject:getSpawnComponent();
                if (nil ~= spawnComponent) then
                    ProjectileHits.templateIds[tostring(spawnComponent:getSpawnTargetId())] = true;
                end
            end
        end
    end

    if (false == canPlayerBeHit()) then
        do return end;
    end

    -- The body of the player: about 0.3 to each side, from the feet (position) 1.4 up, see the capsule in global.scene.
    local playerPosition = prehistoricLax:getPosition();
    local playerHalfWidth = 0.3;
    local playerHeight = 1.4;

    for i = 1, #ProjectileHits.tagNames do
        local projectiles = AppStateManager:getGameObjectController():getGameObjectsFromTagName(ProjectileHits.tagNames[i]);
        if (nil ~= projectiles) then
            for key, projectile in pairs(projectiles) do
                local projectileGameObject = AppStateManager:getGameObjectController():castGameObject(projectile);
                local projectileId = tostring(projectileGameObject:getId());

                if (nil == ProjectileHits.templateIds[projectileId] and nil == ProjectileHits.hitIds[projectileId]) then
                    local size = projectileGameObject:getSize();
                    local radius = math.max(size.x, math.max(size.y, size.z)) * 0.5;
                    local position = projectileGameObject:getPosition();
                    local dx = math.abs(position.x - playerPosition.x);
                    local dy = position.y - playerPosition.y;
                    local dz = math.abs(position.z - playerPosition.z);

                    if (dx <= playerHalfWidth + radius and dy >= -radius and dy <= playerHeight + radius and dz <= 1.0 + radius) then
                        ProjectileHits.hitIds[projectileId] = true;
                        tryStartEnemyAttack(projectileGameObject);
                        -- One hit per frame, the i-frames of the player take care of the rest.
                        do return end;
                    end
                end
            end
        end
    end
end

-- The scraping of a pushed crate (category Object, see Push Categories of the player controller in global.scene). The SimpleSoundComponent
-- "Drag" (Drag1.wav, looping) sits on the player, so it works for every crate in every level. It plays while the push animation runs and
-- the player really moves: a crate stuck at a wall is silent. Switched only on a change, so the loop is not restarted every frame.
-- The same scraping while he slides ducked down a slope (slide shoes, ice): duck pose, on the ground and faster than slideMinSpeed m/s.
-- The crouched walk (Duck Walk Speed 1.5) stays below it and is silent.
DragSound = { sound = nil, isPlaying = false, slideMinSpeed = 2.0 };

function initDragSound()
    DragSound.sound = prehistoricLax:getSimpleSoundComponentFromName("Drag");
    DragSound.isPlaying = false;
    if (nil ~= DragSound.sound) then
        DragSound.sound:setActivated(false);
    end
end

function stopDragSound()
    if (nil ~= DragSound.sound) then
        DragSound.sound:setActivated(false);
    end
    DragSound.sound = nil;
    DragSound.isPlaying = false;
end

function updateDragSound()
    if (nil == DragSound.sound) then
        do return end;
    end

    local isDragging = false;
    local horizontalSpeed = math.abs(prehistoricLax:getPhysicsActiveComponent():getVelocity().x);
    if (true == animationBlender:isAnimationActive(AnimationBlender.ANIM_PUSH)) then
        isDragging = horizontalSpeed > 0.3;
    elseif (true == animationBlender:isAnimationActive(AnimationBlender.ANIM_DUCK) and false == animationBlender:isAnimationActive(AnimationBlender.ANIM_SNEAK)) then
        isDragging = horizontalSpeed > DragSound.slideMinSpeed and false == isPlayerAirborne();
    end

    if (isDragging ~= DragSound.isPlaying) then
        DragSound.isPlaying = isDragging;
        DragSound.sound:setActivated(isDragging);
    end
end

-- Counts the play time of the run (Session.playTime, see init.lua) and shows it top left.
-- An NPC script grants levels (Session.pendingPlayerLevel, e.g. the speedrun elder in Level4). Applied here, because the attributes and
-- the level up (sound, camera, status bar) belong to this script: exactly the experience up to the start of that level is added.
function applyPendingPlayerLevel()
    local targetLevel = Session.pendingPlayerLevel;
    if (nil == targetLevel) then
        do return end;
    end
    Session.pendingPlayerLevel = nil;

    if (getLevel() >= targetLevel) then
        do return end;
    end

    local missingExperience = getTotalExperienceForLevel(targetLevel - 1) - experience:getValueNumber();
    if (missingExperience > 0) then
        addExperience(missingExperience);
    end
    log("[PrehistoricLax] Level granted by an NPC -> level: " .. getLevel());
end

-- Lax says a new record after the final boss: only if the run made it into the best HIGHSCORE_COUNT (see recordHighscore in init.lua).
-- A bit later, so that the kill and a level up have their own moment. The full lists are at the end of the credits.
HIGHSCORE_ANNOUNCE_DELAY = 2.5;

function announceHighscore(timeRank, coinsRank, distanceRank)
    if (nil == timeRank and nil == coinsRank and nil == distanceRank) then
        do return end;
    end

    local lines = {};
    if (nil ~= timeRank) then
        local line = tr("New record! Place {place} of the fastest runs: {time}.");
        line = string.gsub(line, "{place}", function() return tostring(timeRank); end);
        line = string.gsub(line, "{time}", function() return formatPlayTime(Session.playTime); end);
        lines[#lines + 1] = line;
    end
    if (nil ~= coinsRank) then
        local text = "New record! Place {place} for the most coins: {coins}.";
        if (nil ~= timeRank) then
            text = "And place {place} for the most coins: {coins}!";
        end
        local line = tr(text);
        line = string.gsub(line, "{place}", function() return tostring(coinsRank); end);
        line = string.gsub(line, "{coins}", function() return tostring(math.floor(getPlayerAttributeNumber("Coins"))); end);
        lines[#lines + 1] = line;
    end
    if (nil ~= distanceRank) then
        local text = "New record! Place {place} for the longest way: {distance}.";
        if (nil ~= timeRank or nil ~= coinsRank) then
            text = "And place {place} for the longest way: {distance}!";
        end
        local line = tr(text);
        line = string.gsub(line, "{place}", function() return tostring(distanceRank); end);
        line = string.gsub(line, "{distance}", function() return formatWalkedDistance(getPlayerAttributeNumber("WalkedDistance")); end);
        lines[#lines + 1] = line;
    end

    Session.highscoreAnnouncement = { lines = lines, timer = HIGHSCORE_ANNOUNCE_DELAY };
end

function updateHighscoreAnnouncement(dt)
    local announcement = Session.highscoreAnnouncement;
    if (nil == announcement) then
        do return end;
    end

    announcement.timer = announcement.timer - dt;
    -- Not while an NPC talks, say would drop the lines. They come when he is done.
    if (announcement.timer > 0 or true == isNpcTalking()) then
        do return end;
    end

    Session.highscoreAnnouncement = nil;
    sayLines(announcement.lines);
end

-- An unlocked achievement (unlockAchievement in init.lua): Lax says it with the golden sparkles, one after another. Only when nobody talks:
-- not an NPC, not Emma in the shop (the sword is unlocked while she still talks), not Lax himself, else say would cut a line off.
local achievementAnnounceTimer = 0;

function updateAchievementAnnouncement(dt)
    if (nil == AchievementData or 0 == #AchievementData.announcements) then
        achievementAnnounceTimer = 0;
        do return end;
    end

    achievementAnnounceTimer = achievementAnnounceTimer + dt;
    if (achievementAnnounceTimer < ACHIEVEMENTS.announceDelay) then
        do return end;
    end
    if (true == isNpcTalking() or true == isShopSpeech() or true == speechBubbleComponent:isActivated()) then
        do return end;
    end

    local title = takeAchievementAnnouncement();
    if (nil == title) then
        do return end;
    end
    achievementAnnounceTimer = 0;

    local line = tr(ACHIEVEMENTS.announceLine);
    line = string.gsub(line, "{title}", function() return tr(title); end);
    say(line);
    -- Magic4.wav and the golden sparkles around Lax (init.lua)
    playPlayerMagic(true);
end

-- Adds the way the player covered since the last frame to the attribute WalkedDistance (x and y, the depth does not count in 2.5D).
-- Everything that moves the player counts: walking, running, jumping, falling, swimming, being carried by a platform. A position jump
-- (teleporter, respawn) does not, see WALKED_DISTANCE_MAX_STEP. Saved with the attributes in every save game.
function updateWalkedDistance()
    local position = prehistoricLax:getPosition();
    local lastPosition = WalkedDistance.lastPosition;
    WalkedDistance.lastPosition = position;
    if (nil == lastPosition) then
        do return end;
    end

    local deltaX = position.x - lastPosition.x;
    local deltaY = position.y - lastPosition.y;
    local step = math.sqrt(deltaX * deltaX + deltaY * deltaY);
    if (step < WALKED_DISTANCE_MIN_STEP or step > WALKED_DISTANCE_MAX_STEP) then
        do return end;
    end

    local walkedDistance = getPlayerAttribute("WalkedDistance");
    walkedDistance:setValueNumber(walkedDistance:getValueNumber() + step);
end

function updatePlayTime(dt)
    Session.playTime = (Session.playTime or 0) + dt;

    if (nil == PlayTimeHud.text) then
        do return end;
    end

    local seconds = math.floor(Session.playTime);
    if (seconds ~= PlayTimeHud.shownSeconds) then
        PlayTimeHud.shownSeconds = seconds;
        PlayTimeHud.text:setCaption(tr("Time:") .. " " .. formatPlayTime(seconds));
    end
end

---------------------------------------------------------------------------------------------------
-- Karate of the black belt (KARATE in init.lua, Emma teaches it in Level42, see EmmaFightLevel42.lua):
--   heavy kick  the action key (gamepad B), tapped: much damage, throws the enemy away and goes through its armor. Then the leg has to
--               recover (rechargeTime), the bar KarateWindow of the MainGameObject in global.scene shows it filling up.
--               Held down with the sword it stays the charged spin (PlayerWeapons.lua), so only a short tap kicks.
--   light kick  the second attack key (gamepad Y): little damage, but the enemy is stunned (stunTime): it does not move and does not
--               attack. A short cooldown, so nobody can be held for good.
-- The kick is a non looping overlay from the pelvis down and up (KARATE.overlayBone), so the walking state keeps running. On the ground
-- he stands still meanwhile. The hit is checked once, when the clip reaches hitStart: every enemy in front of him within reach. The
-- damage is done by WeaponStick.lua (ThrownObjectHitEvent, like the spin of the sword).
---------------------------------------------------------------------------------------------------
Karate =
{
    kick = nil,              -- the config of the running kick (KARATE.heavyKick / lightKick), nil = no kick
    kickTime = 0,
    kickHitDone = false,
    kickNoHits = false,      -- the lesson: only the movement
    kickLocked = false,
    lightCooldown = 0,
    actionWasDown = false,
    actionPressTime = 0,
    actionArmed = false,
    attack2WasDown = false,
    barWindow = nil,
    barText = nil,
    barProgress = nil,
    barShown = false,
    barTimer = 0,
    barPercent = -1,
    barReady = nil,
    stunTimers = {}
};

local KICK_LOCK_OWNER = "karate";

function isKarateLesson()
    return nil ~= KarateLesson and true == KarateLesson.active;
end

function isKicking()
    return nil ~= Karate.kick;
end

-- Seconds until the heavy kick can be used again. In the Session, so a level change does not refill it.
local function getHeavyKickRecharge()
    return Session.heavyKickRecharge or 0;
end

function stopKick()
    if (nil == Karate.kick) then
        do return end;
    end
    Karate.kick = nil;
    Karate.kickTime = 0;
    if (true == Karate.kickLocked) then
        Karate.kickLocked = false;
        playerController:lockMovement(KICK_LOCK_OWNER, false);
    end
    if (true == animationBlender:isOverlayAnimationActive()) then
        animationBlender:clearOverlayAnimation(ATTACK_BLEND_IN);
    end
end

-- The damage of the heavy kick is fixed (damage), the light kick follows the strength like the punch. WeaponStick.lua multiplies with the
-- strength, so the heavy one is turned into a factor here. Once the strength is high, minDamageFactor keeps it above a punch.
local function getKickDamageFactor(config)
    if (nil == config.damage) then
        return config.damageFactor or 1.0;
    end
    local strengthValue = math.max(1, getPlayerAttributeNumber("Strength") * CUDGEL_DAMAGE_FACTOR);
    return math.max(config.minDamageFactor or 1.0, config.damage / strengthValue);
end

-- Stuns the enemy for 'seconds' (the light kick): no attack (tryStartEnemyAttack), a running attack is broken off, the chase of an
-- AiNavChaseComponent2D is paused and its body is held (updateEnemyStun).
function stunEnemy(enemyGameObject, seconds)
    local enemyId = enemyGameObject:getId();
    if (seconds <= 0 or true == deadEnemies[enemyId]) then
        do return end;
    end
    local current = Karate.stunTimers[enemyId];
    Karate.stunTimers[enemyId] = math.max(current or 0, seconds);

    local state = enemyCombat[enemyId];
    if (nil ~= state) then
        if (true == state.slowed) then
            endEnemyTelegraph(enemyGameObject, state);
        end
        enemyCombat[enemyId] = nil;
        sendEnemyAttackEnded(enemyId, state);
        local profile = getEnemyProfile(enemyGameObject:getTagName());
        local animationComponent = enemyGameObject:getAnimationComponentV2();
        if (nil ~= animationComponent and nil ~= profile and nil ~= profile.locomotionAnimation) then
            local blender = animationComponent:getAnimationBlender();
            if (false == blender:isAnimationActive(AnimationBlender.ANIM_TAKE_DAMAGE)) then
                blender:blend5(AnimationBlender[profile.locomotionAnimation], AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
            end
        end
    end

    if (nil == current) then
        local chase = enemyGameObject:getAiNavChaseComponent2D();
        if (nil ~= chase) then
            chase:setPaused(true);
        end
    end
end

function isEnemyStunned(enemyId)
    return nil ~= Karate.stunTimers[enemyId];
end
_G.isEnemyStunned = isEnemyStunned;

local function endEnemyStun(enemyId)
    Karate.stunTimers[enemyId] = nil;
    local enemyGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(enemyId);
    if (nil == enemyGameObject) then
        do return end;
    end
    local chase = enemyGameObject:getAiNavChaseComponent2D();
    if (nil ~= chase) then
        chase:setPaused(false);
    end
end

function updateEnemyStun(dt)
    for enemyId, timer in pairs(Karate.stunTimers) do
        local enemyGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(enemyId);
        timer = timer - dt;
        if (nil == enemyGameObject or true == deadEnemies[enemyId] or timer <= 0) then
            endEnemyStun(enemyId);
        else
            Karate.stunTimers[enemyId] = timer;
            -- Held where it stands, only gravity goes on.
            local physics = enemyGameObject:getPhysicsActiveComponent();
            if (nil ~= physics) then
                physics:applyRequiredForceForVelocity(Vector3(0, physics:getVelocity().y, 0));
            end
        end
    end
end

-- Every enemy in front of him within the reach of the kick gets it once.
local function hitWithKick(config)
    local controller = AppStateManager:getGameObjectController();
    local center = prehistoricLax:getPosition() + prehistoricLax:getCenterOffset();
    local facing = getFacingSign();
    local damageFactor = getKickDamageFactor(config);
    local enemies = controller:getGameObjectsFromCategory("Enemy");
    -- Attention: the table from C++ starts at index 0, pairs() does not care.
    for key, object in pairs(enemies) do
        local enemy = controller:castGameObject(object);
        local enemyId = enemy:getId();
        if (true ~= deadEnemies[enemyId]) then
            local enemyCenter = enemy:getPosition() + enemy:getCenterOffset();
            local ahead = (enemyCenter.x - center.x) * facing;
            if (ahead >= -KARATE.behindReach and ahead <= config.reach and math.abs(enemyCenter.y - center.y) <= config.reachVertical) then
                local eventData = {};
                eventData["enemyId"] = enemyId;
                eventData["hitDirection"] = Vector3(facing, 0, 0);
                eventData["hitPosition"] = enemyCenter;
                eventData["damageFactor"] = damageFactor;
                eventData["knockbackFactor"] = config.knockbackFactor or 1.0;
                eventData["pierceArmor"] = true == config.pierceArmor;
                AppStateManager:getScriptEventManager():queueEvent(EventType.ThrownObjectHitEvent, eventData);

                if (nil ~= config.stunTime) then
                    local stunTime = config.stunTime;
                    local profile = getEnemyProfile(enemy:getTagName());
                    if (nil ~= profile and (true == profile.isBoss or true == profile.isFinalBoss)) then
                        stunTime = config.bossStunTime or 0;
                    end
                    stunEnemy(enemy, stunTime);
                end
            end
        end
    end
end

-- Starts a kick. noHits: only the movement (the lesson of Level42). Returns true, if it started.
function startKick(config, noHits)
    if (nil == config or nil ~= Karate.kick or true == isAttacking or false == playerController:isInState("WalkingStateJumpNRun")) then
        return false;
    end
    if (true == isCarrying()) then
        return false;
    end
    -- A blow breaks the meditation.
    interruptMonk();
    Karate.kick = config;
    Karate.kickTime = 0;
    Karate.kickHitDone = false;
    Karate.kickNoHits = true == noHits;
    -- On the ground he stands for the kick, in the air the jump goes on.
    if (false == isPlayerAirborne()) then
        Karate.kickLocked = true;
        playerController:lockMovement(KICK_LOCK_OWNER, true);
    end
    animationBlender:setOverlaySpeed(config.speed or 1.0);
    animationBlender:setOverlayAnimationForBoneChain1(AnimationBlender[config.animation], KARATE.overlayBone, ATTACK_BLEND_IN, false);
    return true;
end

-- For the lesson in Level42 (EmmaFightLevel42.lua): "heavy" or "light", only the movement.
function playerLessonKick(kind)
    if ("heavy" == kind) then
        return startKick(KARATE.heavyKick, true);
    end
    return startKick(KARATE.lightKick, true);
end
_G.playerLessonKick = playerLessonKick;

function updateKick(dt)
    if (nil == Karate.kick) then
        do return end;
    end
    if (false == playerController:isInState("WalkingStateJumpNRun")) then
        stopKick();
        do return end;
    end
    Karate.kickTime = Karate.kickTime + dt;
    local config = Karate.kick;
    if (false == Karate.kickHitDone and animationBlender:getOverlayProgress() >= config.hitStart) then
        Karate.kickHitDone = true;
        if (false == Karate.kickNoHits) then
            hitWithKick(config);
        end
    end
    if (false == animationBlender:isOverlayAnimationActive() or Karate.kickTime >= KARATE.kickTimeout) then
        stopKick();
    end
end

-- The two kick keys. The action key kicks only on a short tap (and only if it was pressed while he walked, not to skip a talk).
function updateKarateKeys(dt)
    if (Karate.lightCooldown > 0) then
        Karate.lightCooldown = Karate.lightCooldown - dt;
    end
    if (getHeavyKickRecharge() > 0) then
        Session.heavyKickRecharge = math.max(0, getHeavyKickRecharge() - dt);
    end

    local actionDown = inputDeviceComponent:isActionDown(NOWA_A_ACTION);
    local attack2Down = inputDeviceComponent:isActionDown(NOWA_A_ATTACK_2);
    local actionPressed = true == actionDown and false == Karate.actionWasDown;
    local actionReleased = false == actionDown and true == Karate.actionWasDown;
    local attack2Pressed = true == attack2Down and false == Karate.attack2WasDown;
    Karate.actionWasDown = actionDown;
    Karate.attack2WasDown = attack2Down;

    local canKick = true == isWorldFlagSet(ABILITY_BLACK_BELT) and false == isKarateLesson() and false == isUiModeActive
        and true == playerController:isInState("WalkingStateJumpNRun");

    if (true == actionPressed) then
        Karate.actionPressTime = 0;
        Karate.actionArmed = canKick;
    elseif (true == actionDown) then
        Karate.actionPressTime = Karate.actionPressTime + dt;
    end

    if (false == canKick) then
        if (true == actionReleased) then
            Karate.actionArmed = false;
        end
        do return end;
    end

    if (true == actionReleased and true == Karate.actionArmed and Karate.actionPressTime <= KARATE.tapTime) then
        Karate.actionArmed = false;
        if (getHeavyKickRecharge() <= 0 and true == startKick(KARATE.heavyKick, false)) then
            Session.heavyKickRecharge = KARATE.heavyKick.rechargeTime;
            Karate.barReady = nil;
        end
    end

    if (true == attack2Pressed and Karate.lightCooldown <= 0) then
        if (true == startKick(KARATE.lightKick, false)) then
            Karate.lightCooldown = KARATE.lightKick.cooldown;
        end
    end
end

-- The bar of the heavy kick: shown while the leg recovers and a moment after it is ready again.
local function showKarateBar(show)
    if (nil == Karate.barWindow or Karate.barShown == show) then
        do return end;
    end
    Karate.barShown = show;
    Karate.barWindow:setActivated(show);
end

function updateKarateBar(dt)
    if (nil == Karate.barWindow) then
        do return end;
    end
    local recharge = getHeavyKickRecharge();
    if (recharge > 0) then
        Karate.barTimer = KARATE.barReadyShowTime;
    elseif (Karate.barTimer > 0) then
        Karate.barTimer = Karate.barTimer - dt;
    end
    local show = Karate.barTimer > 0 and false == isKarateLesson();
    showKarateBar(show);
    if (false == show) then
        do return end;
    end
    local ready = recharge <= 0;
    if (ready ~= Karate.barReady) then
        Karate.barReady = ready;
        if (nil ~= Karate.barText) then
            if (true == ready) then
                Karate.barText:setCaption(tr(KARATE.barReadyCaption));
            else
                Karate.barText:setCaption(tr(KARATE.barCaption));
            end
        end
    end
    local percent = math.floor((1 - recharge / KARATE.heavyKick.rechargeTime) * 100 + 0.5);
    if (percent ~= Karate.barPercent and nil ~= Karate.barProgress) then
        Karate.barPercent = percent;
        Karate.barProgress:setValue(percent);
    end
end

-- Called in connect: the bar of the MainGameObject (global.scene), everything of the last scene forgotten.
function resetKarate()
    Karate.kick = nil;
    Karate.kickTime = 0;
    Karate.kickLocked = false;
    Karate.lightCooldown = 0;
    Karate.actionWasDown = true;
    Karate.attack2WasDown = true;
    Karate.actionArmed = false;
    Karate.stunTimers = {};
    Karate.barShown = true;
    Karate.barTimer = 0;
    Karate.barPercent = -1;
    Karate.barReady = nil;
    Karate.barWindow = mainGameObject:getMyGUIWindowComponentFromName(KARATE.barWindowName);
    Karate.barText = mainGameObject:getMyGUITextComponentFromName(KARATE.barTextName);
    Karate.barProgress = mainGameObject:getMyGUIProgressBarComponentFromName(KARATE.barProgressName);
    if (nil == Karate.barWindow) then
        log("[PrehistoricLax] The MyGUIWindowComponent '" .. KARATE.barWindowName .. "' of the MainGameObject is missing in global.scene, no heavy kick bar.");
    end
    showKarateBar(false);
end

-- Emma gives him the black belt at the end of her lesson (EmmaFightLevel42.lua): into the inventory, the kicks are unlocked, and he says
-- what it does (ITEM_PICKUP_SPEECHES.BlackBelt, with the buttons of the current mapping). Returns the seconds his lines need.
function giveBlackBelt()
    rememberInventoryItem(KARATE.beltResource, 1);
    inventoryComponent:addQuantity(KARATE.beltResource, 1);
    setWorldFlag(ABILITY_BLACK_BELT);
    moneySound:setActivated(true);
    playPlayerMagic(true);

    local lines = {};
    local seconds = 0;
    for i = 1, #ITEM_PICKUP_SPEECHES.BlackBelt do
        lines[i] = resolveButtonTags(ITEM_PICKUP_SPEECHES.BlackBelt[i], inputDeviceComponent);
        seconds = seconds + speechDurationFor(lines[i]);
    end
    sayLines(lines);
    return seconds;
end
_G.giveBlackBelt = giveBlackBelt;

-- Shortcut for the 'Use' verb (NOWA_A_USE: gamepad LB / Steam Deck L1, keyboard U): no detour through the verb buttons
-- for lifting a crate, putting it down, pulling a lever or saving. Exactly the same as clicking 'Use', see handleVerb.
---------------------------------------------------------------------------------------------------
-- Big verb buttons for the finger (Steam Deck). The verb buttons in the bar are too small for a finger. On the Deck a tap on one of them
-- does not act yet: the verb buttons open big right there, over the bar (same layout: Read Take Pull / Look Use Talk). A tap on a big button
-- does the verb, a tap anywhere else closes them. With the mouse and in the gamepad mode (ui mode) the small buttons act directly as before.
--
-- The big buttons are PopupTakeButton ... PopupLookButton in global.scene (top level, layer Popup, not focusable). Settings in VERB_POPUP
-- (init.lua).
---------------------------------------------------------------------------------------------------
VerbPopup =
{
    buttons = {},
    isOpen = false,
    mouseWasDown = true,
    -- A short time after opening, a press does not close it: it is still the tap that opened it.
    openGuardTime = 0,
    -- The area of the big buttons (relative screen coordinates), a tap in there belongs to them.
    left = 0, top = 0, right = 0, bottom = 0
};

-- On the Steam Deck the finger is used. Not in the gamepad mode, there the pad focus clicks the small buttons.
function isBigVerbMode()
    return true == Core:isSteamDeck() and false == isUiModeActive;
end

-- Diagnostic for the touch / Select problem on the Steam Deck: logs the verb bar flow with the prefix "[VerbDiag]".
-- Set VERB_DIAG to false once it is understood.
VERB_DIAG = true;

function verbDiag(text)
    if (true == VERB_DIAG) then
        log("[VerbDiag] " .. text .. " | uiMode: " .. tostring(isUiModeActive) .. " popupOpen: " .. tostring(VerbPopup.isOpen) .. " deck: " .. tostring(Core:isSteamDeck()));
    end
end

function closeVerbPopup(reason)
    verbDiag("closeVerbPopup: " .. tostring(reason));
    for verb, button in pairs(VerbPopup.buttons) do
        button:setActivated(false);
    end
    VerbPopup.isOpen = false;
end

function openVerbPopup()
    local layout = VERB_POPUP.layout;
    local width = VERB_POPUP.buttonWidth;
    local height = VERB_POPUP.buttonHeight;
    local spacing = VERB_POPUP.buttonSpacing;

    local columns = 0;
    for row = 1, #layout do
        columns = math.max(columns, #layout[row]);
    end
    local totalWidth = columns * width + (columns - 1) * spacing;
    local totalHeight = #layout * height + (#layout - 1) * spacing;

    local left = math.max(0.01, math.min(0.99 - totalWidth, VERB_POPUP.centerX - totalWidth * 0.5));
    local top = VERB_POPUP.bottom - totalHeight;

    for row = 1, #layout do
        for column = 1, #layout[row] do
            local button = VerbPopup.buttons[layout[row][column]];
            if (nil ~= button) then
                button:setRealPosition(Vector2(left + (column - 1) * (width + spacing), top + (row - 1) * (height + spacing)));
                button:setRealSize(Vector2(width, height));
                button:setActivated(true);
            end
        end
    end

    VerbPopup.isOpen = true;
    verbDiag("openVerbPopup");
    VerbPopup.openGuardTime = 0.25;
    VerbPopup.left = left;
    VerbPopup.top = top;
    VerbPopup.right = left + totalWidth;
    VerbPopup.bottom = top + totalHeight;
end

-- A small verb button of the bar was clicked resp. tapped.
function onVerbButtonClicked(verb)
    verbDiag("bar button clicked: " .. verb);
    -- In the shop a verb button ends the shopping (the mouse has no B).
    if (true == isShopOpen()) then
        PlayerShop.requestExit();
        do return end;
    end
    if (true == isBigVerbMode()) then
        if (false == VerbPopup.isOpen) then
            openVerbPopup();
        end
        do return end;
    end

    handleVerb(verb);
end

function initVerbPopup()
    VerbPopup.buttons = {};
    VerbPopup.isOpen = false;
    VerbPopup.openGuardTime = 0;
    -- A press that is still down from the menu or the scene change is no tap.
    VerbPopup.mouseWasDown = true;

    for i = 1, #CLICK2POINT.verbs do
        local verb = CLICK2POINT.verbs[i];
        local button = mainGameObject:getMyGUIButtonComponentFromName("Popup" .. verb .. "Button");
        if (nil ~= button) then
            button:setActivated(false);
            button:reactOnMouseButtonClick(function(caption)
                verbDiag("big button clicked: " .. verb);
                closeVerbPopup("big button " .. verb);
                handleVerb(verb);
            end);
            VerbPopup.buttons[verb] = button;
        else
            log("[VerbPopup] Popup" .. verb .. "Button is missing in global.scene.");
        end
    end
end

-- Called every frame in update: closes the big buttons on a tap somewhere else, or when the player can not act anymore.
function updateVerbPopup(dt)
    local mouseState = InputDeviceCore:getMouse():getMouseState();
    local isDown = mouseState:buttonDown(Mouse.MB_LEFT);
    local pressed = (true == isDown and false == VerbPopup.mouseWasDown);
    VerbPopup.mouseWasDown = isDown;

    if (false == VerbPopup.isOpen) then
        do return end;
    end

    if (false == isBigVerbMode() or true == isMapViewOpen() or false == playerController:isInState("WalkingStateJumpNRun")) then
        closeVerbPopup("not walking, map or ui mode");
        do return end;
    end

    if (VerbPopup.openGuardTime > 0) then
        VerbPopup.openGuardTime = VerbPopup.openGuardTime - dt;
        do return end;
    end

    if (false == pressed or mouseState.width <= 0 or mouseState.height <= 0) then
        do return end;
    end

    local tapX = mouseState.X.abs / mouseState.width;
    local tapY = mouseState.Y.abs / mouseState.height;

    -- A tap on the big buttons belongs to them.
    if (tapX >= VerbPopup.left and tapX <= VerbPopup.right and tapY >= VerbPopup.top and tapY <= VerbPopup.bottom) then
        do return end;
    end

    closeVerbPopup("tap outside at " .. string.format("%.3f %.3f", tapX, tapY) .. ", popup " .. string.format("%.3f %.3f - %.3f %.3f", VerbPopup.left, VerbPopup.top, VerbPopup.right, VerbPopup.bottom));
end

function updateUseKey()
    local keyDown = inputDeviceComponent:isActionDown(NOWA_A_USE);
    local pressed = (true == keyDown and false == useKeyWasDown);
    useKeyWasDown = keyDown;

    if (false == pressed) then
        do return end;
    end

    -- Not in the ui mode (there the verb buttons are used), not on the map and not while ragdolling, in a portal or pulling a lever.
    if (true == isUiModeActive or true == isMapViewOpen() or false == playerController:isInState("WalkingStateJumpNRun")) then
        do return end;
    end

    -- With empty hands and nothing usable in reach the key does nothing. A refusal on every press of a shortcut would only chatter.
    -- While carrying, handleVerb puts the object down, if there is nothing to use.
    if (false == isCarrying()) then
        local pointOfInterest = findPointOfInterestForVerb("Use");
        if (nil == pointOfInterest or false == supportsVerb(pointOfInterest, "Use")) then
            do return end;
        end
    end

    handleVerb("Use");
end

-- The zoom the camera returns to after a death, a portal or a new level: 1 = the framing of the scene, smaller = the detail camera.
function cameraBaseZoom()
    if (true == Session.detailCamera) then
        return CameraFx.detailZoom or 0.55;
    end
    return 1.0;
end

-- Detail camera on / off: the camera glides closer to Lax (CameraFx.detailZoom) or back to the framing of the scene. Kept in Session for the
-- next levels until the game is quit.
function setDetailCamera(active)
    Session.detailCamera = active;
    followCamera2DComponent:setZoom(cameraBaseZoom(), CameraFx.detailZoomTime or 0.4);
    log("[PrehistoricLax] Detail camera -> " .. (true == active and "on" or "off"));
end

-- A boss fight needs the whole arena in view: the detail camera goes off (switched on again by hand).
PrehistoricLax["onBossFightStartCamera"] = function(eventData)
    if (true == Session.detailCamera) then
        setDetailCamera(false);
    end
end

-- The camera key (gamepad R3, keyboard V). A short press switches the detail camera on / off (closer to Lax, e.g. for trailer videos).
-- Held for CameraFx.cameraModeHoldTime it switches between 3D (perspective) and 2D (orthographic), e.g. for precise jumps, in both camera
-- modes of the menu ("Dynamic" morphs to 2D at the level edges anyway, "2.5D" never does). Both are kept in Session for the next levels
-- until the game is quit. Not while the key belongs to something else: ui mode, map, number pad, piano, pyramid dial, shop.
function updateCameraModeKey(dt)
    local keyDown = inputDeviceComponent:isActionDown(NOWA_A_CAMERA_MODE);
    local wasDown = DetailCamera.keyWasDown;
    DetailCamera.keyWasDown = keyDown;

    local isBlocked = true == isUiModeActive or true == isMapViewOpen() or true == playerController:isInState("NumpadState") or true == playerController:isInState("PianoState")
        or true == playerController:isInState("DialState") or true == playerController:isInState("ShopState");

    if (true == keyDown) then
        if (false == wasDown) then
            DetailCamera.downTime = 0;
            DetailCamera.holdDone = false;
        end
        DetailCamera.downTime = DetailCamera.downTime + dt;
        -- Held long enough: 3D / 2D, once per press.
        if (false == DetailCamera.holdDone and DetailCamera.downTime >= (CameraFx.cameraModeHoldTime or 0.5)) then
            DetailCamera.holdDone = true;
            if (false == isBlocked) then
                Session.cameraOrthographic = (true ~= Session.cameraOrthographic);
                followCamera2DComponent:setForcedOrthographic(Session.cameraOrthographic);
                log("[PrehistoricLax] Camera key -> " .. (true == Session.cameraOrthographic and "2D (orthographic)" or "3D (perspective)"));
            end
        end
        do return end;
    end

    -- Released before the hold time: the short press.
    if (true == wasDown and false == DetailCamera.holdDone and false == isBlocked) then
        setDetailCamera(true ~= Session.detailCamera);
    end
end

function initFootSlope()
    animationBlender:setFootSlopeAlignment(FootSlope.LEFT_FOOT_BONE, FootSlope.RIGHT_FOOT_BONE, FootSlope.MAX_ANGLE, FootSlope.BLEND_TIME);
end

function resetFootSlope()
    if (nil ~= animationBlender) then
        animationBlender:disableFootSlopeAlignment();
    end
end

-- Only while walking on the ground: in the air, while ragdolling, in a portal or at a lever the feet keep the
-- plain animation.
function updateFootSlope()
    local heightAboveGround = playerController:getHeight() - prehistoricLax:getBottomOffset().y;
    local onGround = heightAboveGround <= FootSlope.AIR_HEIGHT and true == playerController:isInState("WalkingStateJumpNRun");
    animationBlender:setFootGroundNormal(playerController:getNormal(), onGround);
end

function initSpeedWind()
    SpeedWind.particle = prehistoricLax:getParticleFxComponentFromName("SpeedWind");
    SpeedWind.isActive = false;
    SpeedWind.isAtTopSpeed = false;
    if (nil ~= SpeedWind.particle) then
        SpeedWind.particle:setActivated(false);
    end
end

function resetSpeedWind()
    if (nil ~= SpeedWind.particle) then
        SpeedWind.particle:setActivated(false);
    end
    SpeedWind.particle = nil;
    SpeedWind.isActive = false;
    SpeedWind.isAtTopSpeed = false;
end

-- Called by reactOnAccelerationChanged, only on a real change of the ramp speed.
function onSpeedRampChanged(tempSpeed, topSpeed)
    SpeedWind.isAtTopSpeed = tempSpeed >= topSpeed * SpeedWind.RAMP_FACTOR;
end

-- Wind streaks only with the speed shoes, when the ramp is through and the player is really that fast.
-- Switched only on a change, so the particle effect is not restarted every frame.
function updateSpeedWind()
    if (nil == SpeedWind.particle) then
        do return end;
    end

    local shouldBlow = false;
    if (true == playerController:getUseAcceleration() and true == SpeedWind.isAtTopSpeed) then
        local physicsActiveComponent = prehistoricLax:getPhysicsActiveComponent();
        local horizontalSpeed = math.abs(physicsActiveComponent:getVelocity().x);
        local maxSpeed = physicsActiveComponent:getMaxSpeed();

        if (true == SpeedWind.isActive) then
            shouldBlow = horizontalSpeed >= maxSpeed * SpeedWind.STOP_FACTOR;
        else
            shouldBlow = horizontalSpeed >= maxSpeed * SpeedWind.START_FACTOR;
        end
    end

    if (shouldBlow ~= SpeedWind.isActive) then
        SpeedWind.isActive = shouldBlow;
        SpeedWind.particle:setActivated(shouldBlow);
    end
end

PrehistoricLax["onPlayerDead"] = function(eventData)
    playerController:requestState("RagDollState");
end

PrehistoricLax["onEnemyDead"] = function(eventData)
    -- Before the enemy counts as dead: the down swing bounces the player off it (bounceFromDownSwing reads the enemy).
    bounceFromDownSwing(eventData["enemyId"]);
    -- The killing blow flashes too (it sends no EnemyHitEvent).
    flashOnHit(AppStateManager:getGameObjectController():getGameObjectFromId(eventData["enemyId"]), false);
    deadEnemies[eventData["enemyId"]] = true;
    enemyCombat[eventData["enemyId"]] = nil;
    enemyBalance.poise[eventData["enemyId"]] = nil;
    enemyBalance.attackCounts[eventData["enemyId"]] = nil;
    passiveEnemies[eventData["enemyId"]] = nil;

    -- Killed by someone else (e.g. Agathe with her pike in Level27, AgatheLevel27.lua): no kill and no experience for the player.
    if (nil ~= eventData["killedBy"]) then
        do return end;
    end

    killedEnemies:setValueNumber(killedEnemies:getValueNumber() + 1);

    -- An end boss is remembered for the rest of the run and in the next save game, see isBossTagName.
    if (true == isBossTagName(eventData["enemyTagName"])) then
        setBossDefeated(eventData["enemyTagName"]);
    end

    -- The last boss: the game is finished once, HARD is unlocked for this player. A new record is said a bit later.
    if (true == isFinalBossTagName(eventData["enemyTagName"])) then
        announceHighscore(markGameCompleted());
    end

    -- The kill, before the experience: addExperience may trigger a level up, and that one wants
    -- its own punch zoom to land on top of this one rather than be swallowed by it.
    followCamera2DComponent:impact(CameraFx.enemyKillImpact);

    -- A group of bosses gives its experience only with the last one, see getExperienceForKillTagName.
    local experience = getExperienceForKillTagName(eventData["enemyTagName"], getLevel());
    -- The same enemy type killed again and again in the same scene (it comes back after saving or a restart) gives less, see REPEAT_KILL_*.
    experience = applyRepeatKillFactor(eventData["enemyTagName"], experience);
    if (experience > 0) then
        addExperience(experience);
    end
end

-- Damage over time while touching something dangerous (spikes, lava). No knockback and no
-- i-frames of its own - but it respects the i-frames of an enemy hit.
-- Only marks the contact, the damage is applied in updateDangerContact, see DANGER_DAMAGE_PER_SECOND.
PrehistoricLax["onPlayerDangerContact"] = function(gameObject0, gameObject1, contact)
    local dangerGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject0);
    if (dangerGameObject:getCategory() ~= "Danger") then
        dangerGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject1);
    end

    -- The rolling stone of a trap is no spike: it kills at once, and lying still it is just a rock. See isDeadlyStone in init.lua.
    if (dangerGameObject:getTagName() == STONE_TAG_NAME) then
        if (true == isDeadlyStone(dangerGameObject, prehistoricLax)) then
            killPlayerByStone();
        end
        do return end;
    end

    -- The mine cart (Level23) is a ride, no spike: standing on it or touching it never hurts. See CART_TAG_NAME in init.lua.
    if (dangerGameObject:getTagName() == CART_TAG_NAME) then
        do return end;
    end

    -- The swinging hammer (Level15) is a blow: HAMMER_HIT.strength at once with knockback and i-frames, see HAMMER_TAG_NAME in init.lua.
    if (dangerGameObject:getTagName() == HAMMER_TAG_NAME) then
        hitPlayerByHammer(dangerGameObject);
        do return end;
    end

    -- The boulder of the mandrill on the hill (Mandrill2.lua, Level19) is a blow like the hammer, but only while it rolls towards the
    -- player: a boulder that lies still or rolls away is just a rock. See BOULDER_TAG_NAME in init.lua.
    if (dangerGameObject:getTagName() == BOULDER_TAG_NAME) then
        if (true == isRollingTowards(dangerGameObject, prehistoricLax, BOULDER_HIT.minSpeed)) then
            hitPlayerByHammer(dangerGameObject, BOULDER_HIT);
        end
        do return end;
    end

    dangerContactActive = true;
    dangerContactTimer = 0;
    dangerContactPosition = prehistoricLax:getPosition();
end

-- The player flies off in the direction the hammer swings. hitPlayer pushes away from the source position, so the source is put
-- behind the player, against the swing. The velocity of the hammer body (its centre of mass moves on the arc) gives the direction;
-- a hammer at its turning point (nearly no velocity) pushes away from the hammer like an enemy.
-- profile: the blow (strength, knockback), HAMMER_HIT if nil. The rolling boulder (BOULDER_HIT) throws the player the same way, in its
-- rolling direction.
function hitPlayerByHammer(hammerGameObject, profile)
    local sourcePosition = hammerGameObject:getPosition();
    local physicsActiveComponent = hammerGameObject:getPhysicsActiveComponent();
    if (nil ~= physicsActiveComponent) then
        local velocityX = physicsActiveComponent:getVelocity().x;
        if (math.abs(velocityX) > 0.5) then
            local playerPosition = prehistoricLax:getPosition();
            local swingSign = 1;
            if (velocityX < 0) then
                swingSign = -1;
            end
            sourcePosition = Vector3(playerPosition.x - swingSign, playerPosition.y, playerPosition.z);
        end
    end
    hitPlayer(sourcePosition, profile or HAMMER_HIT);
end

function updateDangerContact(dt)
    if (false == dangerContactActive) then
        do return end;
    end

    dangerContactTimer = dangerContactTimer + dt;

    -- No callback for a while: still in the danger only if the player has not moved since the last one.
    if (dangerContactTimer > DANGER_CONTACT_GRACE) then
        local delta = prehistoricLax:getPosition() - dangerContactPosition;
        if (math.abs(delta.x) > DANGER_STILL_TOLERANCE or math.abs(delta.y) > DANGER_STILL_TOLERANCE) then
            dangerContactActive = false;
            dangerContactPosition = nil;
            do return end;
        end
    end

    if (false == canPlayerBeHit()) then
        do return end;
    end

    applyDamage(DANGER_DAMAGE_PER_SECOND * dt);

    -- Throttled, see dangerShakeTimer: feeding the shake every frame pins the trauma at full strength
    -- instead of letting it decay.
    if (dangerShakeTimer <= 0) then
        dangerShakeTimer = CameraFx.dangerShakeInterval;
        followCamera2DComponent:addShake(CameraFx.dangerShake);
    end

    if (animationBlender:isAnimationActive(AnimationBlender.ANIM_TAKE_DAMAGE) == false) then
        animationBlender:blend5(AnimationBlender.ANIM_TAKE_DAMAGE, AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, false);
        hurtSound:setActivated(true);
    end
end

-- Starts the enemy's attack, if it may attack right now.
-- isCounter: see Enemy combat, 6. Optional, nil = a normal attack.
-- options: optional, see startEnemyAttack (byContact, antiAir).
function tryStartEnemyAttack(enemyGameObject, isCounter, options)
    if (enemyGameObject == nil) then
        do return end;
    end

    -- A killed enemy does not attack anymore, a stunned one (the light kick) not for now.
    if (true == deadEnemies[enemyGameObject:getId()] or true == isEnemyStunned(enemyGameObject:getId())) then
        do return end;
    end

    if (false == canPlayerBeHit()) then
        do return end;
    end

    -- With the difficulty applied (strength), see getEnemyProfile in init.lua.
    local profile = getEnemyProfile(enemyGameObject:getTagName());

    -- A thrown thing (the pterodactyl's eggs): no swing, no cooldown, no animation. It hurts the
    -- moment it touches the player and that is all it does. Checked BEFORE the facing test: an
    -- egg has no front, it tumbles, so 'looks away from the player' is meaningless for it. The
    -- trade rule does not apply either - a falling egg can not be parried with the cudgel.
    if (true == profile.isProjectile) then
        hitPlayer(enemyGameObject:getPosition(), profile);
        do return end;
    end

    -- The acid frog: every touch hurts, from every side, also jumping on it. The frog's script sends the EnemyNearPlayerEvent while the
    -- player is within its reach, the i-frames of the player space the hits. The cudgel does not parry it either.
    if (true == profile.hurtsOnTouch) then
        hitPlayer(enemyGameObject:getPosition(), profile);
        do return end;
    end

    -- A boss that hits only by script (the mammoth): touching its body does not hurt, otherwise the player could never
    -- jump on its back and slide down. Its blows come as BossStrikeEvent, see onBossStrike.
    if (true == profile.scriptedAttacksOnly) then
        do return end;
    end

    -- An enemy that looks away from the player does not attack.
    if (false == isEnemyFacingPlayer(enemyGameObject)) then
        do return end;
    end

    -- A boss that has made itself defenceless does not attack either, unless its profile says it
    -- still hurts on contact.
    if (true == passiveEnemies[enemyGameObject:getId()] and true ~= profile.hurtsWhileVulnerable) then
        do return end;
    end

    -- Trade rule: the cudgel hits first, the enemy does not get to attack. A counter comes anyway.
    if (true ~= isCounter and true == isPlayerSwingBeatingEnemy(enemyGameObject)) then
        do return end;
    end

    startEnemyAttack(enemyGameObject, profile, isCounter, options);
end

-- With the speed shoes the player was through the enemy before its blow landed, and a blow from behind misses (isEnemyFacingPlayer).
-- Attention: formerly the run was only broken off in tryStartEnemyAttack, behind all its early returns (enemy looks away, player still
-- invulnerable, cudgel first). In all those cases the player kept the speed of the ramp and pushed e.g. the rhino away, before it could
-- attack. Now every contact and every frame in reach of an enemy takes the speed out: the player is back at walking speed.
function breakSpeedRampAtEnemy(enemyGameObject)
    if (nil == enemyGameObject or false == playerController:getUseAcceleration()) then
        do return end;
    end

    if (true == deadEnemies[enemyGameObject:getId()]) then
        do return end;
    end

    -- An egg of the pterodactyl does not stop the player.
    if (true == getEnemyProfile(enemyGameObject:getTagName()).isProjectile) then
        do return end;
    end

    playerController:resetAccelerationRamp();
end

-- Sent by the enemy's script every frame while the player is within its attack reach. Without this the enemy
-- only attacked on body contact - and the cudgel reaches further, so a coyote that turns around on
-- every hit never touched the player and never attacked.
PrehistoricLax["onEnemyNearPlayer"] = function(eventData)
    local enemyGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(eventData["enemyId"]);
    breakSpeedRampAtEnemy(enemyGameObject);
    -- A body that hurts by touching him (the dive of the toucan, Toucan.lua sendDiveTouch).
    if (true == eventData["touch"]) then
        hitPlayerByTouch(enemyGameObject);
        do return end;
    end
    tryStartEnemyAttack(enemyGameObject, true == eventData["counter"]);
end

-- The hit of a body that hurts by the touch itself, sent only while it overlaps the player (the dive of the toucan): no wind-up, no
-- impact delay, no facing test. With the wind-up / active window in front of the enemy (startEnemyAttack) the diving
-- toucan was past the player before its window opened and only bounced off him. The trade rule stays: a swing in its damage window wins.
function hitPlayerByTouch(enemyGameObject)
    if (nil == enemyGameObject or true == deadEnemies[enemyGameObject:getId()]) then
        do return end;
    end
    if (false == canPlayerBeHit()) then
        do return end;
    end
    local profile = getEnemyProfile(enemyGameObject:getTagName());
    if (nil == profile) then
        do return end;
    end
    if (true == passiveEnemies[enemyGameObject:getId()] and true ~= profile.hurtsWhileVulnerable) then
        do return end;
    end
    if (true == isPlayerSwingBeatingEnemy(enemyGameObject)) then
        do return end;
    end
    hitPlayer(enemyGameObject:getPosition(), profile);
end

-- Every landed blow on an enemy (EnemyHitEvent of WeaponStick.lua and the other weapons, not the killing one, not a blocked one):
--   hit-stop   the camera freezes for ENEMY_COMBAT.hitStop seconds, the blow reads. 0 = off.
--   poise      profile.poise hits within ENEMY_COMBAT.poiseWindow (hits in its recovery count recoverPoiseFactor times): it breaks out
--              with a counter after its flinch.
--   anti-air   profile.antiAirAfter hits in a row out of a jump: the counter goes upwards (reaches antiAirReachVertical higher).
-- Bosses with their own script (scriptedAttacksOnly) do this themselves, e.g. Brachiosaurus.lua, Sabertooth.lua (backoff).
PrehistoricLax["onEnemyHitForBalance"] = function(eventData)
    -- The down swing bounces the player off the enemy below him, also off its armor.
    bounceFromDownSwing(eventData["enemyId"]);

    -- Every blow flashes the enemy up, a blocked one only faintly.
    flashOnHit(AppStateManager:getGameObjectController():getGameObjectFromId(eventData["enemyId"]), true == eventData["blocked"]);

    if (true == eventData["blocked"]) then
        do return end;
    end

    local enemyId = eventData["enemyId"];
    if (true == deadEnemies[enemyId]) then
        do return end;
    end
    local enemyGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(enemyId);
    if (nil == enemyGameObject) then
        do return end;
    end
    local profile = getEnemyProfile(enemyGameObject:getTagName());
    if (nil == profile or true == profile.isProjectile) then
        do return end;
    end

    if (ENEMY_COMBAT.hitStop > 0) then
        followCamera2DComponent:startHitstop(ENEMY_COMBAT.hitStop);
    end

    if (true == profile.hurtsOnTouch or true == profile.scriptedAttacksOnly) then
        do return end;
    end

    -- Interrupt (the coyote always hit on the first contact, even when he was quicker): a hit before its blow is out (in
    -- the wind-up or the impact delay) breaks the attack off. Not a counter: that one comes because he hit. The enemy's own script plays
    -- its flinch, else it goes back to its locomotion (an enemy that does not flinch while its attack clip runs would loop in it).
    -- Formerly that was all, and a player who kept hitting broke every new wind-up off again: the gorilla never rolled,
    -- he could beat it without it doing anything. Now the broken off attack is followed by a counter after interruptPause (poise counter,
    -- see updateEnemyPoise): the trade rule and the cooldown do not hold that one back, and it can not be broken off.
    local attackState = enemyCombat[enemyId];
    local interrupted = false;
    if (nil ~= attackState and false == attackState.isCounter and (attackState.telegraphTimer > 0 or attackState.impactTimer >= 0)) then
        interrupted = true;
        endEnemyTelegraph(enemyGameObject, attackState);
        attackState.telegraphTimer = 0;
        attackState.impactTimer = -1;
        attackState.activeTimer = 0;
        attackState.recoverTimer = 0;
        attackState.comboLeft = 0;
        attackState.cooldownTimer = ENEMY_COMBAT.interruptPause;
        local interruptedBlender = enemyGameObject:getAnimationComponentV2():getAnimationBlender();
        if (false == interruptedBlender:isAnimationActive(AnimationBlender.ANIM_TAKE_DAMAGE)) then
            interruptedBlender:blend5(AnimationBlender[profile.locomotionAnimation], AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
        end
    end

    -- Front counter (the elephant): a hit from the front makes it strike back at once, with the wind-up frontCounter. From
    -- behind it only flinches (its own script). An attack that is only recovering is ended for it, like in fireEnemyPoiseCounter.
    if (nil ~= profile.frontCounter and true == isEnemyFacingPlayer(enemyGameObject)) then
        local frontState = enemyCombat[enemyId];
        if (nil ~= frontState and frontState.telegraphTimer <= 0 and frontState.impactTimer < 0 and frontState.activeTimer <= 0) then
            enemyCombat[enemyId] = nil;
        end
        local frontOptions = {};
        frontOptions.telegraphTime = profile.frontCounter;
        -- Hit out of a jump: the blow reaches up (anti-air).
        frontOptions.antiAir = true == isPlayerAirborne();
        tryStartEnemyAttack(enemyGameObject, true, frontOptions);
        do return end;
    end

    local poise = enemyBalance.poise[enemyId];
    -- The break-out is coming already.
    if (nil ~= poise and poise.counterTimer > 0) then
        do return end;
    end

    -- The counter after an interrupt (see above).
    if (true == interrupted) then
        if (nil == poise) then
            poise = { hits = 0, airHits = 0, windowTimer = 0, counterTimer = 0, counterAntiAir = false };
            enemyBalance.poise[enemyId] = poise;
        end
        poise.hits = 0;
        poise.airHits = 0;
        poise.counterAntiAir = true == isPlayerAirborne();
        poise.counterTimer = math.max(0.05, ENEMY_COMBAT.interruptPause);
        poise.windowTimer = math.max(poise.windowTimer, poise.counterTimer);
        do return end;
    end

    if (nil == profile.poise and nil == profile.antiAirAfter) then
        do return end;
    end

    if (nil == poise) then
        poise = { hits = 0, airHits = 0, windowTimer = 0, counterTimer = 0, counterAntiAir = false };
        enemyBalance.poise[enemyId] = poise;
    end

    -- A hit in its recovery (after the blow, before it walks again) or while it stands open counts more: the player is meant to hit
    -- there, but not to stand in front of it forever.
    local weight = 1;
    local state = enemyCombat[enemyId];
    if (nil ~= state and state.telegraphTimer <= 0 and state.impactTimer < 0 and state.activeTimer <= 0 and (state.recoverTimer > 0 or state.openTimer > 0)) then
        weight = ENEMY_COMBAT.recoverPoiseFactor;
    end
    poise.hits = poise.hits + weight;
    poise.windowTimer = ENEMY_COMBAT.poiseWindow;
    if (true == isPlayerAirborne()) then
        poise.airHits = poise.airHits + 1;
    else
        poise.airHits = 0;
    end

    local breakOut = false;
    if (nil ~= profile.antiAirAfter and poise.airHits >= profile.antiAirAfter) then
        breakOut = true;
        poise.counterAntiAir = true;
    elseif (nil ~= profile.poise and poise.hits >= profile.poise) then
        breakOut = true;
        poise.counterAntiAir = false;
    end

    if (true == breakOut) then
        poise.hits = 0;
        poise.airHits = 0;
        poise.counterTimer = math.max(0.05, profile.damageDuration or 0);
        poise.windowTimer = math.max(poise.windowTimer, poise.counterTimer);
    end
end

-- Sent by a boss while it holds still after its own attack. See passiveEnemies.
PrehistoricLax["onEnemyVulnerable"] = function(eventData)
    passiveEnemies[eventData["enemyId"]] = eventData["isVulnerable"];
end

-- Sent by a boss that hits by script (Mammoth.lua) at the moment its blow lands:
--   enemyId, sourcePosition (where the blow comes from, the player is thrown away from it),
--   strengthFactor (times the strength of the profile), knockbackHorizontal, knockbackUp,
--   onlyGrounded (true = only hurts a player standing on the ground, e.g. the shock wave of the stomp: jumping over it is the dodge).
-- The boss script has already checked the reach. Here only what the player's side decides: i-frames, ragdoll, in the air.
PrehistoricLax["onBossStrike"] = function(eventData)
    local enemyId = eventData["enemyId"];
    if (true == deadEnemies[enemyId] or false == canPlayerBeHit()) then
        do return end;
    end

    if (true == eventData["onlyGrounded"]) then
        local heightAboveGround = playerController:getHeight() - prehistoricLax:getBottomOffset().y;
        if (heightAboveGround > FootSlope.AIR_HEIGHT) then
            do return end;
        end
    end

    local enemyGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(enemyId);
    if (nil == enemyGameObject) then
        do return end;
    end

    -- A copy of the profile (with the difficulty applied), only strength and knockback of this blow are changed.
    local profile = getEnemyProfile(enemyGameObject:getTagName());
    local strike = {};
    for key, value in pairs(profile) do
        strike[key] = value;
    end
    strike.strength = profile.strength * eventData["strengthFactor"];
    strike.playerKnockbackHorizontal = eventData["knockbackHorizontal"];
    strike.playerKnockbackUp = eventData["knockbackUp"];

    breakSpeedRampAtEnemy(enemyGameObject);
    hitPlayer(eventData["sourcePosition"], strike);
end

-- Called once when the player's body starts touching an enemy's body.
PrehistoricLax["onPlayerEnemyContactOnce"] = function(gameObject0, gameObject1, contact)
    local enemyGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject0);
    if (enemyGameObject:getCategory() ~= "Enemy") then
        enemyGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject1);
    end

    breakSpeedRampAtEnemy(enemyGameObject);
    -- byContact: on a long enemy the body may be touched farther away than its blow reaches, see isPlayerInImpactReach.
    local options = {};
    options.byContact = true;
    tryStartEnemyAttack(enemyGameObject, nil, options);
end

---------------------------------------------------------------------------------------------------
-- States
--
-- Same shape the lua state machine has always used: enter(gameObject),
-- execute(gameObject, dt) and exit(gameObject), all optional. They run in the SAME state
-- machine as the C++ walking state, so exactly one of them is active at a time.
---------------------------------------------------------------------------------------------------

RagDollState = { };

-- Player/Platform has friction 0 (WallSlide), so nothing slowed the dead body down: a push (a coyote, the death knockback) made
-- it glide through the whole level. The rag bones take the linear damping of the component when they are created, so it is raised before
-- setState("Ragdolling") and given back on exit. Kept in this table, not as new locals (upvalue limit).
RagDollState.LINEAR_DAMPING = 0.6;     -- tune: higher = the dead body stops sooner
-- The death cry: the hurt sound (Hurt2.ogg) restarted and played deeper, so it differs from an ordinary hit.
RagDollState.DEATH_SOUND_PITCH = 0.75; -- tune: lower = deeper

local ragDollTime = 0;

-- Swallowed: the weapons hang at his hand (own game objects at a tag point, see WEAPONS in init.lua). They go with him, else the club
-- stayed where his hand was. Hidden again every frame until the respawn, in case something shows the weapon in the hand again.
function hideWeaponsSwallowed(logIt)
    for weaponName, weapon in pairs(WEAPONS.list) do
        local weaponGameObject = AppStateManager:getGameObjectController():getGameObjectFromName(weapon.objectName);
        if (nil ~= weaponGameObject) then
            if (true == logIt or true == weaponGameObject:isVisible()) then
                log("[PrehistoricLax] Swallowed: hiding weapon " .. weapon.objectName);
            end
            weaponGameObject:setVisible(false);
        elseif (true == logIt) then
            log("[PrehistoricLax] Swallowed: weapon game object not found: " .. weapon.objectName);
        end
    end
end

RagDollState["enter"] = function(gameObject)
    ragDollTime = PLAYER_RAGDOLL_TIME;
    isInvulnerable = true;

    -- Swallowed (killPlayerSwallowed): the player is gone, no cry (the enemy that ate him makes the noise), no ragdoll, no knockback.
    local swallowed = (true == RagDollState.swallowed);

    -- Every kind of death (hit, spikes, lava, stone ...) gets the death cry Die.wav. The hurt sound of the killing hit is stopped, so both
    -- do not play over each other.
    -- Without the Die component: the hurt sound restarted with a deeper pitch. setActivated(true) sets the pitch of the component, so the
    -- deeper pitch comes after it, and the next ordinary hit sounds normal again.
    if (nil ~= dieSound and false == swallowed) then
        if (nil ~= hurtSound) then
            hurtSound:setActivated(false);
        end
        dieSound:setActivated(false);
        dieSound:setActivated(true);
    elseif (nil ~= hurtSound and false == swallowed) then
        hurtSound:setActivated(false);
        hurtSound:setActivated(true);
        hurtSound:setPitch(RagDollState.DEATH_SOUND_PITCH);
    end

    -- A swing that was still in the air when the last energy went is dropped here.
    stopAttack();

    -- The ragdoll owns the body now: no blinking. Swallowed he stays hidden until the respawn.
    invulnerableTimer = 0;
    setPlayerVisible(false == swallowed);

    -- No input while lying on the floor. Only the owner 'ragdoll' can release this lock again.
    playerController:lockMovement("ragdoll", true);

    if (true == swallowed) then
        hideWeaponsSwallowed(true);
        local velocity = playerController:getPhysicsComponent():getVelocity();
        playerController:getPhysicsComponent():setVelocity(Vector3(0, velocity.y, 0));
        followCamera2DComponent:addShake(CameraFx.deathShake);
        followCamera2DComponent:startHitstop(CameraFx.deathHitstop);
        followCamera2DComponent:setZoom(CameraFx.deathZoom * cameraBaseZoom(), CameraFx.deathZoomTime);
        do return end;
    end

    local ragDollComponent = playerController:getPhysicsRagDollComponent();
    if (nil ~= ragDollComponent) then
        RagDollState.originalLinearDamping = ragDollComponent:getLinearDamping();
        ragDollComponent:setLinearDamping(RagDollState.LINEAR_DAMPING);
        ragDollComponent:setState("Ragdolling");
    end

    -- ONE impulse backwards, then the physics alone decides: the body flies a bit, falls and stays.
    --
    -- Attention: not applyRequiredForceForVelocity / applyOmegaForce. Both commands are LATCHED by
    -- the physics and re-applied in every substep until the next command arrives - and in this state
    -- none arrives. The former per frame push of (4, 0, 0) was therefore held forever, with a vertical
    -- velocity of 0 on top: the dead player floated and slid out of the level, spinning.
    playerController:getPhysicsComponent():applyRequiredForceForJumpVelocity(Vector3(-getFacingSign() * PLAYER_DEATH_KNOCKBACK_HORIZONTAL, PLAYER_DEATH_KNOCKBACK_UP, 0));

    -- Death gets the hardest jolt in the game plus a slow push in, which is what separates it
    -- from an ordinary hit: the hit is a jolt and over, the death keeps closing in on the body.
    followCamera2DComponent:addShake(CameraFx.deathShake);
    followCamera2DComponent:startHitstop(CameraFx.deathHitstop);
    followCamera2DComponent:setZoom(CameraFx.deathZoom * cameraBaseZoom(), CameraFx.deathZoomTime);
end

RagDollState["execute"] = function(gameObject, dt)
    ragDollTime = ragDollTime - dt;

    if (true == RagDollState.swallowed) then
        hideWeaponsSwallowed(false);
    end

    if (ragDollTime <= 0 and false == isRespawning) then
        -- From here on nothing of the dead player may reach the global values anymore, see disconnect.
        isRespawning = true;
        -- Only a save game of THIS run, see getRunSaveName in init.lua: after Start in the menu the old save games of the
        -- player are not taken anymore.
        local runSaveName = getRunSaveName();
        if (nil ~= runSaveName) then
            -- Back to the last save point: scene, player position and all global values come from the file.
            loadGame(runSaveName);
        else
            -- No save point reached yet: everything starts over with the editor values of the first scene.
            startNewRun();
        end

    end
end

RagDollState["exit"] = function(gameObject)
    isInvulnerable = false;
    RagDollState.swallowed = false;

    -- Attention: on a scene change (respawn, loadGame) the state machine leaves this state from the C++ disconnect, and the
    -- disconnect of this script has already cleared playerController by then. The new scene builds the player fresh anyway.
    if (nil == playerController) then
        do return end;
    end

    local ragDollComponent = playerController:getPhysicsRagDollComponent();
    if (nil ~= ragDollComponent) then
        if (nil ~= RagDollState.originalLinearDamping) then
            ragDollComponent:setLinearDamping(RagDollState.originalLinearDamping);
            RagDollState.originalLinearDamping = nil;
        end
        ragDollComponent:setState("Inactive");
    end

    playerController:lockMovement("ragdoll", false);

    -- Back to the authored framing. Without this the respawned player would keep the death zoom.
    followCamera2DComponent:setZoom(cameraBaseZoom(), CameraFx.deathZoomTime);
end

---------------------------------------------------------------------------------------------------
-- Thrown away by an enemy hit (values from hitPlayer).
--
-- A state of its own, because the walking state sends its own velocity every frame - even with
-- locked input - and overwrote the knockback at once. While this state runs, the walking state
-- does not, so nothing else drives the body.
---------------------------------------------------------------------------------------------------

KnockbackState = { };

local knockbackTimer = 0;

KnockbackState["enter"] = function(gameObject)
    knockbackTimer = knockbackTime;
    -- The damage clip after a hit, the salto after playerDodgeJump.
    local animationId = KnockbackState.animation or AnimationBlender.ANIM_TAKE_DAMAGE;
    KnockbackState.animation = nil;
    animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, 0.05, false);
    playerController:getPhysicsComponent():applyRequiredForceForVelocity(Vector3(knockbackVelocityX, knockbackVelocityUp, 0));
end

KnockbackState["execute"] = function(gameObject, dt)
    animationBlender:addTime(dt * playerController:getAnimationSpeed() / animationBlender:getLength(), "PlayerControllerJumpNRunComponent");

    -- The velocity command is latched by the physics, so it must be refreshed every frame. The
    -- horizontal part is held, the vertical part is left to gravity.
    local physicsComponent = playerController:getPhysicsComponent();
    physicsComponent:applyRequiredForceForVelocity(Vector3(knockbackVelocityX, physicsComponent:getVelocity().y, 0));

    knockbackTimer = knockbackTimer - dt;
    if (knockbackTimer <= 0) then
        playerController:requestState("WalkingStateJumpNRun");
    end
end

---------------------------------------------------------------------------------------------------

PortalState = { };

PortalState["enter"] = function(gameObject)
    stopAttack();

    playerController:lockMovement("portal", true);

    -- Pull back while the portal path plays. The player has no control here, so a wider framing
    -- costs him nothing and shows where he is being taken - the cheapest way to make a scripted
    -- transition read as deliberate rather than as a loss of control.
    followCamera2DComponent:setZoom(CameraFx.portalZoom * cameraBaseZoom(), CameraFx.portalZoomTime);

    local portal = playerController:getInteractionGameObject();
    local pathFollow = portal:getAiPathFollowComponent();

    local referenceId = portal:getReferenceId();
    AppStateManager:getGameObjectController():activateGameObjectComponentsFromReferenceId(referenceId, true);

    pathFollow:setActivated(true);
    pathFollow:reactOnPathGoalReached(function()
        pathFollow:setActivated(false);
        AppStateManager:getGameObjectController():activateGameObjectComponentsFromReferenceId(referenceId, false);

        -- Back to wherever the player came from, instead of hardcoding the walk state.
        playerController:requestPreviousState();
    end);
end

PortalState["execute"] = function(gameObject, dt)
    if (animationBlender:isAnimationActive(AnimationBlender.ANIM_WALK_NORTH) == false) then
        animationBlender:blend5(AnimationBlender.ANIM_WALK_NORTH, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
    end

    animationBlender:addTime(dt * playerController:getAnimationSpeed() / animationBlender:getLength(), "PlayerControllerJumpNRunComponent");
end

PortalState["exit"] = function(gameObject)
    playerController:lockMovement("portal", false);
    playerController:setInteractionGameObject(nil);

    followCamera2DComponent:setZoom(cameraBaseZoom(), CameraFx.portalZoomTime);
end

---------------------------------------------------------------------------------------------------
-- Pulling a lever
--
-- Same shape as the PortalState: the action key hands the lever over as the interaction game object,
-- this state owns the player while the animation runs, and everything that carries the lever's
-- REFERENCE ID - the gate, its slider actuator, its sound - is switched on from here.
--
-- Attention: the references are deliberately NOT switched off again at the end. The portal does
-- that because its path has finished; a gate has to keep travelling and then stay open until
-- something closes it on purpose.
---------------------------------------------------------------------------------------------------

LeverState = { };

local leverTimer = 0;

-- The side the lever swings to (+1 / -1), set in performAction, see swingLever in init.lua. A table: no new upvalue for connect.
-- puzzle: true for a puzzle lever (isPuzzleLever below): it calls its puzzle instead of the ReferenceId and swings back in exit.
LeverPull = { swingSign = 1, puzzle = false };

LeverState["enter"] = function(gameObject)
    -- A swing that was still in the air when the key was pressed is dropped here.
    stopAttack();

    -- No input while the lever is being pulled
    playerController:lockMovement("mechanics", true);

    local lever = playerController:getInteractionGameObject();

    animationBlender:blend5(AnimationBlender[LEVER_ANIMATION], AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, false);
    leverTimer = LEVER_PULL_TIME;

    -- The lever itself swings over, towards the player.
    swingLever(lever, LeverPull.swingSign);
    lever:getSimpleSoundComponent():setActivated(true);

    if (true == LeverPull.puzzle) then
        -- The puzzle moves its sliders itself and says what happened.
        local lines = pullPuzzleLever(lever);
        if (nil ~= lines) then
            sayLines(lines);
        end
        do return end;
    end

    AppStateManager:getGameObjectController():activateGameObjectComponentsFromReferenceId(lever:getReferenceId(), true);
end

LeverState["execute"] = function(gameObject, dt)
    animationBlender:addTime(dt * playerController:getAnimationSpeed() / animationBlender:getLength(), "PlayerControllerJumpNRunComponent");

    leverTimer = leverTimer - dt;
    if (leverTimer <= 0) then
        -- Back to wherever the player came from, instead of hardcoding the walk state.
        playerController:requestPreviousState();
    end
end

LeverState["exit"] = function(gameObject)
    playerController:lockMovement("mechanics", false);
    -- Attention: 'lever' was not defined here (a global nil), the line threw an error and the rest of exit never ran.
    local lever = playerController:getInteractionGameObject();
    if (nil ~= lever) then
        lever:getSimpleSoundComponent():setActivated(false);
        -- A puzzle lever swings back to the middle, so it can be pulled again.
        if (true == LeverPull.puzzle) then
            local hinge = lever:getJointHingeActuatorComponent();
            if (nil ~= hinge) then
                hinge:setTargetAngle(Degree(0));
            end
        end
    end
    LeverPull.puzzle = false;
    playerController:setInteractionGameObject(nil);
end

-- The lever puzzles, see LEVER_PUZZLES in init.lua. The logic lives in LeverPuzzle.lua, the levers are known by their names.
-- Called in connect.
function initLeverPuzzle()
    LeverPuzzle.setup();
    ConveyorLever.setup();
end

function resetLeverPuzzle()
    LeverPuzzle.reset();
    ConveyorLever.reset();
end

function updateLeverPuzzle(dt)
    LeverPuzzle.update(dt);
    ConveyorLever.update(dt);
end

-- true: the lever belongs to the lever puzzle of this scene or turns a conveyor (performAction 'pullLever'). Both can be pulled again
-- and again and swing back to the middle.
-- The reset lever of the wheel riddle (Level40/WheelPuzzle.lua) too.
function isPuzzleLever(lever)
    if (nil ~= _G.isWheelPuzzleLever and true == _G.isWheelPuzzleLever(lever)) then
        return true;
    end
    return true == LeverPuzzle.isLever(lever) or true == ConveyorLever.isLever(lever);
end

-- Moves the sliders of the puzzle (or turns the conveyor, or turns the wheels of the riddle back) and returns the lines the player says,
-- or nil (LeverState enter).
function pullPuzzleLever(lever)
    if (nil ~= _G.isWheelPuzzleLever and true == _G.isWheelPuzzleLever(lever)) then
        return _G.pullWheelPuzzleLever(lever);
    end
    if (true == ConveyorLever.isLever(lever)) then
        return ConveyorLever.pull(lever);
    end
    return LeverPuzzle.pull(lever);
end

-- The slide shoes, see SlideShoes.lua. Called in connect / disconnect / update.
function initSlideShoes()
    SlideShoes.setup();
end

function resetSlideShoes()
    SlideShoes.reset();
end

function updateSlideShoes(dt)
    SlideShoes.update(dt);
end

---------------------------------------------------------------------------------------------------
-- Picking something up ('Take')
--
-- The player bends down with the pickup animation and the item is taken in the middle of it (GRAB_TIME), so it does not
-- vanish before the hand is there. If the state is left earlier (e.g. hit by an enemy), the item is taken in exit anyway.
---------------------------------------------------------------------------------------------------

-- The velocity command of the walking state is LATCHED by the physics. A player who was walking when the state started
-- would slide on (e.g. running into the pumpkin and picking it up), so the horizontal part is held at 0 every frame, the vertical part is left to gravity.
-- Defined before PickupState, because PickupState uses it too.
local function holdPlayerInPlace()
    local physicsComponent = playerController:getPhysicsComponent();
    physicsComponent:applyRequiredForceForVelocity(Vector3(0, physicsComponent:getVelocity().y, 0));
end

PickupState = { };

local Pickup =
{
    TIME = 1.0,
    GRAB_TIME = 0.5,
    timer = 0,
    item = nil,
    -- The function that really takes the item, e.g. takeItem or takeEnergyPointOfInterest
    take = nil,
    done = false
};

function startPickup(item, take)
    Pickup.item = item;
    Pickup.take = take;
    Pickup.done = false;
    playerController:requestState("PickupState");
end

local function finishPickup()
    if (true == Pickup.done) then
        do return end;
    end
    Pickup.done = true;

    if (nil ~= Pickup.item and nil ~= Pickup.take) then
        Pickup.take(Pickup.item);
    end
    Pickup.item = nil;
    Pickup.take = nil;
end

PickupState["enter"] = function(gameObject)
    stopAttack();
    -- No input while bending down
    playerController:lockMovement("pickup", true);

    -- Bending down only for an item at the feet. One that lies higher (the shoes on the pedestal) is grabbed in front of him.
    local animationId = AnimationBlender.ANIM_PICKUP_1;
    if (nil ~= Pickup.item and Pickup.item:getPosition().y - prehistoricLax:getPosition().y > PICKUP_HIGH_ITEM_HEIGHT) then
        animationId = AnimationBlender[PICKUP_HIGH_ANIMATION];
    end
    animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, false);
    Pickup.timer = 0;
    holdPlayerInPlace();
end

PickupState["execute"] = function(gameObject, dt)
    -- lockMovement only blocks the input, the latched walking velocity would let him slide over the ground while bending down.
    holdPlayerInPlace();
    animationBlender:addTime(dt * playerController:getAnimationSpeed() / animationBlender:getLength(), "PlayerControllerJumpNRunComponent");

    Pickup.timer = Pickup.timer + dt;
    if (Pickup.timer >= Pickup.GRAB_TIME) then
        finishPickup();
    end

    if (Pickup.timer >= Pickup.TIME) then
        playerController:requestPreviousState();
    end
end

PickupState["exit"] = function(gameObject)
    finishPickup();
    playerController:lockMovement("pickup", false);
end

---------------------------------------------------------------------------------------------------
-- Reading a stone plate ('Read')
--
-- The player turns towards the plate and reads its lines out loud (PLATE_TEXTS in init.lua). He stays turned and can
-- not walk or jump as long as the lines are up. Only the action key (gamepad B) ends it earlier, the speech bubble then
-- simply goes on.
--
-- A state of its own, because the walking state holds the facing left or right every frame and would turn the
-- player straight back. Turning goes through the omega force like everywhere else, never setOrientation (see the 2D
-- turning in WalkingStateJumpNRun). Back in the walking state, its facing hold turns the player back on its own.
---------------------------------------------------------------------------------------------------

ReadState = { };

-- Formerly left, right and jump ended the reading too. Then the player simply walked off, as if he was never locked.
local function isAnyReadAbortKeyDown()
    return inputDeviceComponent:isActionDown(NOWA_A_ACTION);
end

-- Seconds, until all captions of the speech bubble are through. With the typewriter (run speech) the duration of a caption
-- is spent revealing the text, the SpeechBubbleComponent then holds each finished caption 3 seconds on top
-- (CAPTION_HOLD_AFTER_REVEAL_SECONDS).
local SPEECH_HOLD_AFTER_REVEAL = 3.0;

function getSpeechSequenceTime(bubble)
    local hold = 0;
    if (true == bubble:getRunSpeech()) then
        hold = SPEECH_HOLD_AFTER_REVEAL;
    end

    local count = bubble:getCaptionCount();
    if (count <= 1) then
        return bubble:getSpeechDuration() + hold;
    end

    local time = 0;
    for i = 0, count - 1 do
        -- Attention: the captions of the component start at index 0.
        time = time + bubble:getSpeechDurationAt(i) + hold;
    end
    return time;
end

-- The orientation that looks at the plate, around the up axis only. The default direction of the player is +Z
-- (facing right is +90 degrees), so the yaw is atan2(x, z) of the way to the plate.
local function getReadTargetOrientation(plate)
    local delta = plate:getPosition() - prehistoricLax:getPosition();
    local deltaZ = delta.z;
    local deltaX = delta.x;
    if (math.abs(deltaZ) < Reading.MIN_DEPTH) then
        -- Right on the walking line: just turn to the side the plate is on.
        deltaZ = 0;
        if (deltaX >= 0) then
            deltaX = 1;
        else
            deltaX = -1;
        end
    end
    return Quaternion(Radian(math.atan2(deltaX, deltaZ)), Vector3(0, 1, 0));
end

function startReading(plate)
    local plateLines = PLATE_TEXTS[plate:getName()];
    if (nil == plateLines) then
        plateLines = PLATE_TEXT_FALLBACK;
    end

    -- Buttons named with a tag ({JUMP}, {ATTACK_1}, ...) show the current mapping, see resolveButtonTags in init.lua. A copy, the table stays as it is.
    local lines = {};
    for i = 1, #plateLines do
        lines[i] = resolveButtonTags(plateLines[i], inputDeviceComponent);
    end

    sayLines(lines);

    -- From the bubble itself, so the reading pause of the typewriter counts too. The sum of speechDurationFor was shorter
    -- than the captions are really up.
    Reading.duration = getSpeechSequenceTime(speechBubbleComponent);

    Reading.plate = plate;
    playerController:requestState("ReadState");
end

ReadState["enter"] = function(gameObject)
    stopAttack();
    playerController:lockMovement("read", true);
    holdPlayerInPlace();
    animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);

    Reading.timer = 0;
    Reading.keysWereDown = isAnyReadAbortKeyDown();
    Reading.targetOrientation = nil;
    if (nil ~= Reading.plate) then
        Reading.targetOrientation = getReadTargetOrientation(Reading.plate);
    end
end

ReadState["execute"] = function(gameObject, dt)
    animationBlender:addTime(dt * playerController:getAnimationSpeed() / animationBlender:getLength(), "PlayerControllerJumpNRunComponent");

    -- Every frame: applyOmegaForceRotateTo turns a bit more each time and releases the omega by itself once the
    -- player looks at the plate.
    if (nil ~= Reading.targetOrientation) then
        playerController:getPhysicsComponent():applyOmegaForceRotateTo(Reading.targetOrientation, Vector3(0, 1, 0), Reading.TURN_STRENGTH);
    end
    holdPlayerInPlace();

    Reading.timer = Reading.timer + dt;

    local keysDown = isAnyReadAbortKeyDown();
    local newPress = (true == keysDown and false == Reading.keysWereDown);
    Reading.keysWereDown = keysDown;

    if (true == newPress or Reading.timer >= Reading.duration) then
        playerController:requestPreviousState();
    end
end

ReadState["exit"] = function(gameObject)
    -- On a scene change the state is left from the C++ disconnect, after the disconnect of this script, see RagDollState.
    if (nil == playerController) then
        do return end;
    end

    -- Attention: the omega is LATCHED by the physics. Without the zero command a hit in the middle of the turn (KnockbackState
    -- commands no omega) would let the player spin on.
    playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, 0, 0));
    playerController:lockMovement("read", false);
    Reading.plate = nil;
    Reading.targetOrientation = nil;
end

---------------------------------------------------------------------------------------------------
-- Talking to an NPC ('Talk')
--
-- The player stands still and can not walk or jump, as long as the captions of the NPC are up (startNpcTalk). Like the
-- reading, only the action key (gamepad B) ends it earlier, the speech bubble of the NPC then simply goes on.
-- A state of its own and not only the lock, because the walking state would still run its idle branch, turns and the
-- duck toggle, and the lock owner could be taken by someone else first (lockMovement keeps the first owner).
---------------------------------------------------------------------------------------------------

TalkState = { };

-- For NPC scripts: keeps the player standing for the given seconds from now on, e.g. while he answers the NPC (see
-- EmmaLevel5.lua). Does nothing, if the talk is already over or was ended with the action key.
function holdTalk(seconds)
    if (nil == playerController or false == playerController:isInState("TalkState")) then
        do return end;
    end
    Talking.duration = math.max(Talking.duration, Talking.timer + seconds);
end

-- Attention: the NPC scripts are modules of their own. A function of this module is not global for them (module(..., package.seeall)
-- puts it into the table PrehistoricLax), so 'nil ~= holdTalk' in EmmaLevel5.lua was always false. Published for them here.
_G.holdTalk = holdTalk;
_G.getSpeechSequenceTime = getSpeechSequenceTime;
-- For object scripts that let the player speak by themselves (Level39/DarkMachine.lua).
_G.playerSay = say;
_G.playerSayLines = sayLines;
-- For scene scripts that let the player jump away by himself (Level42/EmmaFightLevel42.lua).
_G.playerDodgeJump = playerDodgeJump;

-- For NPC scripts with an exchange of several lines (AgatheLevel36.lua): true while the player is held in a talk. False once he
-- skipped it (B) or it ran out, then the NPC script stops its exchange.
function isPlayerInTalk()
    return nil ~= playerController and true == playerController:isInState("TalkState");
end
_G.isPlayerInTalk = isPlayerInTalk;

TalkState["enter"] = function(gameObject)
    stopAttack();
    playerController:lockMovement("talk", true);
    holdPlayerInPlace();
    -- Should the player just have been turning, the latched omega of the walking state would let him spin on.
    playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, 0, 0));
    animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);

    Talking.timer = 0;
    Talking.keysWereDown = isAnyReadAbortKeyDown();
    Talking.afterDecision = false;

    -- He turns to the NPC he talks to.
    Talking.targetOrientation = nil;
    local talkNpcId = Talking.talkNpcId or Talking.npcId;
    if (nil ~= talkNpcId) then
        local npc = AppStateManager:getGameObjectController():getGameObjectFromId(talkNpcId);
        if (nil ~= npc) then
            Talking.targetOrientation = getReadTargetOrientation(npc);
        end
    end
end

TalkState["execute"] = function(gameObject, dt)
    animationBlender:addTime(dt * playerController:getAnimationSpeed() / animationBlender:getLength(), "PlayerControllerJumpNRunComponent");

    -- Every frame a bit more, applyOmegaForceRotateTo releases the omega by itself once he looks at the NPC (see ReadState).
    if (nil ~= Talking.targetOrientation) then
        playerController:getPhysicsComponent():applyOmegaForceRotateTo(Talking.targetOrientation, Vector3(0, 1, 0), Reading.TURN_STRENGTH);
    end
    holdPlayerInPlace();

    Talking.timer = Talking.timer + dt;

    -- The NPC asked something and waits for the answer (SpeechDecisionComponent, e.g. the speedrun elder in Level4). The answer buttons
    -- take the keys (B picks 'No' there), so nothing here ends the talk meanwhile, also not the max overrun.
    if (true == isNpcDeciding()) then
        Talking.keysWereDown = isAnyReadAbortKeyDown();
        Talking.duration = math.max(Talking.duration, Talking.timer);
        Talking.afterDecision = true;
        do return end;
    end

    local keysDown = isAnyReadAbortKeyDown();
    -- The B that just answered 'No' is no skip: the answer buttons may have closed before this state saw the press.
    if (true == Talking.afterDecision) then
        Talking.afterDecision = false;
        Talking.keysWereDown = true;
    end
    local newPress = (true == keysDown and false == Talking.keysWereDown);
    Talking.keysWereDown = keysDown;

    -- Attention: formerly only the computed time ended the talk. Ran the bubble of the NPC longer than that (pop in, the hold after
    -- each caption, a slower frame), the state ended while the NPC was still talking: the player was free and simply jumped away,
    -- and holdTalk of the NPC script came too late. Now the player stays as long as the bubble of the NPC is up, the time
    -- (with holdTalk for the answer of the player) only holds him longer.
    -- B skips the talk: the bubble of the NPC and the answer of the player go away too, not only the hold of the player.
    if (true == newPress) then
        -- The babbling ('Speech' sound of the typewriter, e.g. Agathe in Level10) is stopped here too, the bubble alone did not always do it.
        local talkNpcId = Talking.talkNpcId or Talking.npcId;
        if (nil ~= talkNpcId) then
            local npc = AppStateManager:getGameObjectController():getGameObjectFromId(talkNpcId);
            if (nil ~= npc) then
                if (nil ~= npc:getSpeechBubbleComponent()) then
                    npc:getSpeechBubbleComponent():setActivated(false);
                end
                local speechSound = npc:getSimpleSoundComponentFromName("Speech");
                if (nil ~= speechSound) then
                    speechSound:setActivated(false);
                end
            end
            Talking.npcId = nil;
            Talking.talkNpcId = nil;
        end
        if (nil ~= speechBubbleComponent) then
            speechBubbleComponent:setActivated(false);
        end
        playerController:requestPreviousState();
        do return end;
    end

    local overrun = (Talking.timer >= Talking.duration + Talking.MAX_OVERRUN);
    if (true == newPress or (Talking.timer >= Talking.duration and (false == isNpcTalking() or true == overrun))) then
        playerController:requestPreviousState();
    end
end

TalkState["exit"] = function(gameObject)
    -- On a scene change the state is left from the C++ disconnect, after the disconnect of this script, see RagDollState.
    if (nil == playerController) then
        do return end;
    end

    playerController:lockMovement("talk", false);
    -- Should he still be turning, the latched omega would let him spin on in the walking state.
    if (nil ~= Talking.targetOrientation) then
        playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, 0, 0));
        Talking.targetOrientation = nil;
    end
    Talking.duration = 0;
    Talking.timer = 0;
    Talking.afterDecision = false;
    Talking.talkNpcId = nil;

    -- The answer of an NPC question was picked with gamepad A (jump): the player must not jump, until it is released, see UiRelease.
    if (true == inputDeviceComponent:isActionDown(NOWA_A_JUMP)) then
        playerController:lockMovement("ui", true);
        UiRelease.waitForJumpRelease = true;
    end
end

---------------------------------------------------------------------------------------------------
-- The full exploration map ('Map' key, gamepad RB)
--
-- The player stands still while it is open, the gamepad walks the cursor of the map and sets the own markers:
--   D-pad: level to level, left stick / arrow keys: cell to cell, A: set or change the marker (in the editor: OK),
--   Y: remove the marker, LT / RT: zoom, B or the map key: close (in the editor: cancel), D-pad in the editor: the
--   prepared texts ('User Marker Labels' of the ExplorationMapComponent). Mouse and touch click the cells and buttons.
-- A state of its own like the ReadState: the punch (action key) and the heavy blow only work in the walking state, so
-- they keep quiet while the map is open. Opened only on the ground, the state holds the player in place.
---------------------------------------------------------------------------------------------------

MapState = { };

local MAP_KEYS = { "a", "b", "y", "map", "up", "down", "left", "right", "zoomIn", "zoomOut" };

-- Gamepad only while the marker editor is open: the keyboard types into it then (Enter and Escape are handled by the
-- editor itself), Space or 'e' must not confirm or cancel.
-- Attention: formerly only the D-pad picked the prepared texts in the editor, the left stick did nothing and no hint said so.
-- Now the left stick works too (its gamepad buttons, not the arrow keys, they move the caret), see EDIT_HINT.
local function isMapKeyDown(key, editing)
    local input = inputDeviceComponent;
    if ("a" == key) then
        if (true == editing) then
            return input:isButtonDown(InputDeviceModule.BUTTON_A);
        end
        return input:isActionDown(NOWA_A_JUMP);
    elseif ("b" == key) then
        if (true == editing) then
            return input:isButtonDown(InputDeviceModule.BUTTON_B);
        end
        return input:isActionDown(NOWA_A_ACTION);
    elseif ("up" == key) then
        return true == input:isButtonDown(InputDeviceModule.BUTTON_DPAD_UP) or (true == editing and true == input:isButtonDown(InputDeviceModule.BUTTON_LEFT_STICK_UP));
    elseif ("down" == key) then
        return true == input:isButtonDown(InputDeviceModule.BUTTON_DPAD_DOWN) or (true == editing and true == input:isButtonDown(InputDeviceModule.BUTTON_LEFT_STICK_DOWN));
    elseif ("left" == key) then
        return true == input:isButtonDown(InputDeviceModule.BUTTON_DPAD_LEFT) or (true == editing and true == input:isButtonDown(InputDeviceModule.BUTTON_LEFT_STICK_LEFT));
    elseif ("right" == key) then
        return true == input:isButtonDown(InputDeviceModule.BUTTON_DPAD_RIGHT) or (true == editing and true == input:isButtonDown(InputDeviceModule.BUTTON_LEFT_STICK_RIGHT));
    elseif ("y" == key) then
        -- Attention: formerly the action ATTACK_2, which is not Y in every configuration, then nothing removed the marker. The Y button itself,
        -- in the editor too (removes the marker that is being edited).
        return input:isButtonDown(InputDeviceModule.BUTTON_Y);
    end

    if (true == editing) then
        do return false end;
    end

    if ("map" == key) then
        return input:isActionDown(NOWA_A_MAP);
    -- LT and RT together open the Lua console (GameState.cpp), the map does not zoom then.
    elseif ("zoomIn" == key) then
        return true == input:isButtonDown(InputDeviceModule.BUTTON_RT) and false == input:isButtonDown(InputDeviceModule.BUTTON_LT);
    elseif ("zoomOut" == key) then
        return true == input:isButtonDown(InputDeviceModule.BUTTON_LT) and false == input:isButtonDown(InputDeviceModule.BUTTON_RT);
    end
    return false;
end

-- Fills MapView.presses with the keys pressed in THIS frame (rising edge). A key that is still down from before does nothing.
local function readMapPresses()
    local editing = MapView.explorationMap:isMarkerEditOpen();
    for i = 1, #MAP_KEYS do
        local key = MAP_KEYS[i];
        local down = isMapKeyDown(key, editing);
        MapView.presses[key] = (true == down and true ~= MapView.wasDown[key]);
        MapView.wasDown[key] = down;
    end
end

-- Called in connect: the map of this scene, nil in a scene without one.
function initMapView()
    MapView.open = false;
    MapView.hintEditing = false;
    MapView.wasDown = {};
    MapView.presses = {};
    MapView.moving = false;
    MapView.moveTimer = 0;
    MapView.mapWasDown = false;
    MapView.explorationMap = nil;
    if (nil ~= mainGameObject) then
        MapView.explorationMap = mainGameObject:getExplorationMapComponent();
    end
    if (nil ~= MapView.explorationMap) then
        MapView.explorationMap:setFullMapHint(MapView.HINT);
    end
end

function resetMapView()
    MapView.open = false;
    MapView.explorationMap = nil;
    setMapMenuLocked(false);
end

-- The menu (Start / Escape, GameState::openMenu) is locked while the full map is open. Global, not local: the main chunk is near the local limit.
function setMapMenuLocked(locked)
    local value = 0;
    if (true == locked) then
        value = 1;
    end
    AppStateManager:getGameProgressModule():setGlobalNumberValue("MenuLocked", value);
end

function isMapViewOpen()
    return MapView.open;
end

---------------------------------------------------------------------------------------------------
-- Speech bubbles and the mini map
--
-- The round mini map top right (ExplorationMapComponent in global.scene) is MyGUI and lies above everything, also above the speech
-- bubbles (Level27: the text of the Buddha plate could not be read). While a speech bubble near the player is really on screen
-- (SpeechBubbleComponent isBubbleShown), the mini map fades out, afterwards it fades in again (setMiniMapAlpha, no rebuild, no wait).
-- A global table, because of the upvalue limit of connect/update.
---------------------------------------------------------------------------------------------------
BubbleMap =
{
    -- Alpha of the mini map while a bubble is up (0 = gone) and the fade in alpha per second.
    FADED_ALPHA = 0.0,
    FADE_SPEED = 5.0,
    -- Seconds the mini map stays out after the last bubble frame: between two captions and at the start of the typewriter the bubble is
    -- hidden for a frame or two, the mini map shall not flash up then.
    HOLD_TIME = 0.4,
    holdTimer = 0.0,
    -- Only bubbles of game objects this close to the player (x and y) can be on screen.
    RANGE_X = 14.0,
    RANGE_Y = 9.0,
    -- Ids (strings) of the game objects with a SpeechBubbleComponent, the player included. Ids, no pointers: an NPC can be deleted.
    speakerIds = {},
    alpha = 1.0
};

function initBubbleMap()
    BubbleMap.speakerIds = {};
    BubbleMap.alpha = 1.0;
    BubbleMap.holdTimer = 0.0;
    -- Attention: NOT getGameObjectsFromComponent. It sorts by the number in the name (extractNumber in LuaScriptApi.cpp) and threw
    -- 'invalid stoi argument' for the player "PrehistoricLax", whose name has no number. getGameObjects does not sort.
    local objects = AppStateManager:getGameObjectController():getGameObjects();
    if (nil ~= objects) then
        for key, object in pairs(objects) do
            local speaker = AppStateManager:getGameObjectController():castGameObject(object);
            if (nil ~= speaker and nil ~= speaker:getSpeechBubbleComponent()) then
                BubbleMap.speakerIds[#BubbleMap.speakerIds + 1] = speaker:getId();
            end
        end
    end
end

function resetBubbleMap()
    if (nil ~= MapView.explorationMap) then
        MapView.explorationMap:setMiniMapAlpha(1.0);
    end
    BubbleMap.speakerIds = {};
    BubbleMap.alpha = 1.0;
    BubbleMap.holdTimer = 0.0;
end

local function isAnyBubbleNearPlayer()
    local player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    if (nil == player) then
        return false;
    end
    local playerPosition = player:getPosition();
    for i = 1, #BubbleMap.speakerIds do
        local speaker = AppStateManager:getGameObjectController():getGameObjectFromId(BubbleMap.speakerIds[i]);
        if (nil ~= speaker) then
            local bubble = speaker:getSpeechBubbleComponent();
            if (nil ~= bubble and true == bubble:isBubbleShown()) then
                local delta = speaker:getPosition() - playerPosition;
                if (math.abs(delta.x) <= BubbleMap.RANGE_X and math.abs(delta.y) <= BubbleMap.RANGE_Y) then
                    return true;
                end
            end
        end
    end
    return false;
end

function updateBubbleMap(dt)
    if (nil == MapView.explorationMap) then
        do return end;
    end

    -- Out at once, so not a single frame of the bubble is hidden; back in softly.
    local alpha = 1.0;
    if (true == isAnyBubbleNearPlayer()) then
        BubbleMap.holdTimer = BubbleMap.HOLD_TIME;
        alpha = BubbleMap.FADED_ALPHA;
    elseif (BubbleMap.holdTimer > 0.0) then
        BubbleMap.holdTimer = BubbleMap.holdTimer - dt;
        alpha = BubbleMap.alpha;
    else
        alpha = math.min(1.0, BubbleMap.alpha + BubbleMap.FADE_SPEED * dt);
    end

    if (alpha ~= BubbleMap.alpha) then
        BubbleMap.alpha = alpha;
        -- The component skips equal values itself, but this saves the call.
        MapView.explorationMap:setMiniMapAlpha(alpha);
    end
end

-- Called every frame in update: the map key opens the map, while walking on the ground. Closing is done by the MapState.
function updateMapKey()
    if (nil == MapView.explorationMap or true == MapView.open) then
        MapView.mapWasDown = true;
        do return end;
    end

    local mapDown = inputDeviceComponent:isActionDown(NOWA_A_MAP);
    local pressed = (true == mapDown and false == MapView.mapWasDown);
    MapView.mapWasDown = mapDown;
    if (false == pressed) then
        do return end;
    end

    if (true == isUiModeActive or true == UiRelease.waitForJumpRelease or true == isKarateLesson() or false == playerController:isInState("WalkingStateJumpNRun")) then
        do return end;
    end

    local heightAboveGround = playerController:getHeight() - prehistoricLax:getBottomOffset().y;
    if (heightAboveGround > FootSlope.AIR_HEIGHT) then
        do return end;
    end

    playerController:requestState("MapState");
end

-- Left stick / arrow keys: one cell at once, then repeating while held.
local function updateMapCursorMove(dt)
    local input = inputDeviceComponent;
    local deltaX = 0;
    local deltaY = 0;
    if (true == input:isActionDown(NOWA_A_LEFT)) then
        deltaX = -1;
    elseif (true == input:isActionDown(NOWA_A_RIGHT)) then
        deltaX = 1;
    end
    if (true == input:isActionDown(NOWA_A_UP)) then
        deltaY = 1;
    elseif (true == input:isActionDown(NOWA_A_DOWN)) then
        deltaY = -1;
    end

    -- Attention: a stick that is held a little diagonally reported both directions, the cursor went diagonally and seemed to skip cells.
    -- Only the stronger direction of the stick counts (the arrow keys have the same strength, there the horizontal one wins).
    if (0 ~= deltaX and 0 ~= deltaY) then
        if (math.abs(input:getLeftStickVerticalMovingStrength()) > math.abs(input:getLeftStickHorizontalMovingStrength())) then
            deltaX = 0;
        else
            deltaY = 0;
        end
    end

    if (0 == deltaX and 0 == deltaY) then
        MapView.moving = false;
        MapView.moveTimer = 0;
        do return end;
    end

    -- A new direction while the stick is held starts again with one step and the delay, instead of going on in the repeat rhythm.
    if (deltaX ~= MapView.moveDeltaX or deltaY ~= MapView.moveDeltaY) then
        MapView.moving = false;
    end
    MapView.moveDeltaX = deltaX;
    MapView.moveDeltaY = deltaY;

    if (false == MapView.moving) then
        MapView.moving = true;
        MapView.moveTimer = MapView.MOVE_DELAY;
        MapView.explorationMap:moveMapCursor(deltaX, deltaY);
        do return end;
    end

    MapView.moveTimer = MapView.moveTimer - dt;
    if (MapView.moveTimer <= 0) then
        MapView.moveTimer = MapView.MOVE_REPEAT;
        MapView.explorationMap:moveMapCursor(deltaX, deltaY);
    end
end

-- The hint top right follows the marker editor, so the player sees how to pick a text with the gamepad.
local function updateMapHint(map)
    local editing = map:isMarkerEditOpen();
    if (editing == MapView.hintEditing) then
        do return end;
    end
    MapView.hintEditing = editing;
    if (true == editing) then
        map:setFullMapHint(MapView.EDIT_HINT);
    else
        map:setFullMapHint(MapView.HINT);
    end
end

local function updateMapView(dt)
    local map = MapView.explorationMap;
    updateMapHint(map);
    readMapPresses();
    local presses = MapView.presses;

    if (true == map:isMarkerEditOpen()) then
        if (true == presses.a) then
            map:confirmMarkerEdit();
        elseif (true == presses.y) then
            map:removeMarkerAtCursor();
        elseif (true == presses.b) then
            map:cancelMarkerEdit();
        elseif (true == presses.right or true == presses.down) then
            map:cycleMarkerLabel(1);
        elseif (true == presses.left or true == presses.up) then
            map:cycleMarkerLabel(-1);
        end
        do return end;
    end

    if (true == presses.b or true == presses.map) then
        playerController:requestPreviousState();
        do return end;
    end

    if (true == presses.a) then
        map:editMarkerAtCursor();
    elseif (true == presses.y) then
        map:removeMarkerAtCursor();
    elseif (true == presses.zoomIn) then
        map:zoomFullMap(1.25);
    elseif (true == presses.zoomOut) then
        map:zoomFullMap(0.8);
    elseif (true == presses.left) then
        map:jumpMapCursor(-1, 0);
    elseif (true == presses.right) then
        map:jumpMapCursor(1, 0);
    elseif (true == presses.up) then
        map:jumpMapCursor(0, 1);
    elseif (true == presses.down) then
        map:jumpMapCursor(0, -1);
    end

    updateMapCursorMove(dt);
end

MapState["enter"] = function(gameObject)
    stopAttack();
    playerController:lockMovement("map", true);
    holdPlayerInPlace();
    playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, 0, 0));
    animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);

    MapView.open = true;
    MapView.moving = false;
    MapView.moveTimer = 0;
    -- Start (pad) / Escape must not open the menu over the map: after Continue the map took the Start press as a click into the marker
    -- editor. GameState::openMenu does nothing while MenuLocked is set, the map closes with B / the map key.
    setMapMenuLocked(true);
    -- What is down right now (e.g. the map key) does not count.
    MapView.wasDown = {};
    readMapPresses();

    -- Left while the editor was open (e.g. a hit): the normal hint again.
    if (true == MapView.hintEditing) then
        MapView.hintEditing = false;
        MapView.explorationMap:setFullMapHint(MapView.HINT);
    end

    -- Mouse and touch (Steam Deck) click the cells and buttons of the map.
    PointerManager:showMouse(true);
    MapView.explorationMap:showFullMap(true);
end

MapState["execute"] = function(gameObject, dt)
    animationBlender:addTime(dt * playerController:getAnimationSpeed() / animationBlender:getLength(), "PlayerControllerJumpNRunComponent");
    holdPlayerInPlace();

    if (nil == MapView.explorationMap) then
        playerController:requestPreviousState();
        do return end;
    end

    updateMapView(dt);
end

MapState["exit"] = function(gameObject)
    MapView.open = false;
    setMapMenuLocked(false);

    -- On a scene change the state is left from the C++ disconnect, after the disconnect of this script, see RagDollState.
    if (nil == playerController) then
        do return end;
    end

    -- Also when a hit ends the state (KnockbackState): the map closes and the editor with it.
    if (nil ~= MapView.explorationMap) then
        MapView.explorationMap:showFullMap(false);
    end
    playerController:lockMovement("map", false);
    PointerManager:showMouse(false);
end

---------------------------------------------------------------------------------------------------
-- The code lock of a treasure chest ('Use' on the chest, Level10)
--
-- The chest carries a VirtualNumpadComponent. 'Use' opens it, the player stands still while it is open (NumpadState). The code
-- comes from GEOCACHES in init.lua. A wrong code keeps the pad open (reactOnWrongCode), the right one opens the chest for good
-- (openGeocache sets the opened flag, the lid turns, the treasure appears).
---------------------------------------------------------------------------------------------------

NumpadState = { };

function startCodeLock(chest)
    local numpad = chest:getVirtualNumpadComponent();
    if (nil == numpad) then
        say("The stone wheels do not move at all.");
        do return end;
    end

    local sceneName = Core:getSceneName();
    local geocache = GEOCACHES[sceneName];
    if (nil ~= geocache and nil ~= geocache.code) then
        numpad:setCode(geocache.code);
    end

    CodeLock.chest = chest;
    CodeLock.numpad = numpad;
    CodeLock.sceneName = sceneName;

    -- Both are called on the logic thread, when OK resp. Cancel is pressed on the pad.
    numpad:reactOnClosed(function(accepted, text)
        onCodeLockClosed(accepted, text);
    end);
    numpad:reactOnWrongCode(function(text)
        say(randomLine(CodeLock.WRONG_LINES));
    end);

    playerController:requestState("NumpadState");
end

function onCodeLockClosed(accepted, text)
    if (false == accepted) then
        say(CodeLock.CANCEL_LINE);
        do return end;
    end

    openGeocache(CodeLock.sceneName);
    sayLines(CodeLock.OPEN_LINES);
end

NumpadState["enter"] = function(gameObject)
    stopAttack();
    playerController:lockMovement("numpad", true);
    holdPlayerInPlace();
    playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, 0, 0));
    animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);

    -- Mouse and touch (Steam Deck) click the keys of the pad.
    PointerManager:showMouse(true);
    if (nil ~= CodeLock.numpad) then
        CodeLock.numpad:open();
    end
end

NumpadState["execute"] = function(gameObject, dt)
    animationBlender:addTime(dt * playerController:getAnimationSpeed() / animationBlender:getLength(), "PlayerControllerJumpNRunComponent");
    holdPlayerInPlace();

    -- OK with the right code or Cancel closes the pad (it switches itself off).
    if (nil == CodeLock.numpad or false == CodeLock.numpad:isActivated()) then
        playerController:requestPreviousState();
    end
end

NumpadState["exit"] = function(gameObject)
    local numpad = CodeLock.numpad;
    CodeLock.numpad = nil;
    CodeLock.chest = nil;

    -- On a scene change the state is left from the C++ disconnect, after the disconnect of this script, see RagDollState.
    if (nil == playerController) then
        do return end;
    end

    -- Left while the pad is still open (e.g. a hit): it closes, reactOnClosed reports it as cancelled.
    if (nil ~= numpad and true == numpad:isActivated()) then
        numpad:cancel();
    end

    playerController:lockMovement("numpad", false);
    PointerManager:showMouse(false);

    -- OK was pressed with gamepad A (jump): the player must not jump, until it is released, see UiRelease.
    if (true == inputDeviceComponent:isActionDown(NOWA_A_JUMP)) then
        playerController:lockMovement("ui", true);
        UiRelease.waitForJumpRelease = true;
    end
end

---------------------------------------------------------------------------------------------------
-- Playing the piano ('Use' on the piano, Level13 for now), see PIANO in init.lua
--
-- The logic lives in PlayerPiano.lua. Like the number pad the player stands still while he plays. Left / right picks a key, A plays
-- it, B (or a tap away from the keys) ends it. A hit ends it too (KnockbackState).
-- He turns towards the piano like towards a plate (getReadTargetOrientation, omega force every frame). Back in the walking state,
-- its facing hold turns him back to the side.
---------------------------------------------------------------------------------------------------

PianoState = { };

-- The orientation towards the piano body, set in enter.
local pianoTargetOrientation = nil;

-- true, once the sheet music lies on the piano (world flag PIANO.sheetFlag, so a save game remembers it).
function isPianoSheetPlaced()
    return nil == PIANO.sheetFlag or true == isWorldFlagSet(PIANO.sheetFlag);
end

-- The sheet music on the piano (PIANO.sheetName, HideOnConnect). Shown in the first update after connect, because HideOnConnect
-- hides it during connect, see updatePianoSheet.
local pianoSheetRestorePending = false;

local function showPianoSheet()
    if (nil == PIANO.sheetName) then
        do return end;
    end
    local sheet = AppStateManager:getGameObjectController():getGameObjectFromName(PIANO.sheetName);
    if (nil ~= sheet) then
        sheet:setVisible(true);
    end
end

function placePianoSheet()
    setWorldFlag(PIANO.sheetFlag);
    showPianoSheet();
    -- Magic4.wav (the SimpleSoundComponent "Magic" of the player) and the glitter.
    playPlayerMagic(true);
    sayLines(PIANO.sheetPlacedLines);
end

function updatePianoSheet(dt)
    updateShackDoorVanish(dt);
    if (false == pianoSheetRestorePending) then
        do return end;
    end
    pianoSheetRestorePending = false;
    if (nil ~= PIANO.sheetFlag and true == isWorldFlagSet(PIANO.sheetFlag)) then
        showPianoSheet();
    end
    -- The rewards of the piano (Level27) come back like the sheet: the door that was unlocked is gone, the bolt of Emma's song lies
    -- there again, as long as it was not taken (a taken one is deleted by applyWorldState).
    if (true == isWorldFlagSet(PIANO.solvedFlag)) then
        openShackDoor(false);
    end
    if (nil ~= PIANO.ducklings and true == isWorldFlagSet(PIANO.ducklings.flag)) then
        showPianoBolt();
    end
end

-- true: the point of interest is a reward of the piano that is not there yet (PIANO.ducklings.itemName before the song, the Buddha
-- (MONK.itemName) before F E E D unlocked the shack).
function isPianoRewardLocked(name)
    if (nil ~= PIANO.ducklings and name == PIANO.ducklings.itemName) then
        return false == isWorldFlagSet(PIANO.ducklings.flag);
    end
    if (name == MONK.itemName) then
        return false == isWorldFlagSet(PIANO.solvedFlag);
    end
    return false;
end

-- The lightning bolt of Emma's song (PIANO.ducklings.itemName, HideOnConnect) in front of the piano.
function showPianoBolt()
    if (nil == PIANO.ducklings or nil == PIANO.ducklings.itemName) then
        do return end;
    end
    local bolt = AppStateManager:getGameObjectController():getGameObjectFromName(PIANO.ducklings.itemName);
    if (nil ~= bolt) then
        bolt:setVisible(true);
    end
end

-- The wooden door of the shack (PIANO.doorName). 2026-11-23: it no longer swings open on its hinge, it vanishes like the key doors:
-- Lax got stuck on the open door in the entrance and had to jump like mad to get in. animated true: F E E D was just played, the
-- door clicks (its SimpleSoundComponent PIANO.doorSoundName, lever1.wav like the key doors) and is deleted SHACK_DOOR_VANISH_DELAY
-- seconds later, so the click is not cut off by deleting its game object. false: the scene is entered again, it is deleted at once.
-- Attention: deleteGameObject deletes at the end of the frame, the door is looked up by name, so a second call finds nothing.
SHACK_DOOR_VANISH_DELAY = 0.35;
-- > 0: seconds until the clicked door is deleted, see updateShackDoorVanish.
local shackDoorVanishTimer = 0;

local function deleteShackDoor()
    local door = AppStateManager:getGameObjectController():getGameObjectFromName(PIANO.doorName);
    if (nil ~= door) then
        AppStateManager:getGameObjectController():deleteGameObject(door:getId());
    end
end

function openShackDoor(animated)
    if (nil == PIANO.doorName) then
        do return end;
    end
    local door = AppStateManager:getGameObjectController():getGameObjectFromName(PIANO.doorName);
    if (nil == door) then
        log("[Piano] Door not found: " .. PIANO.doorName);
        do return end;
    end
    if (true == animated and nil ~= PIANO.doorSoundName) then
        local sound = door:getSimpleSoundComponentFromName(PIANO.doorSoundName);
        if (nil ~= sound) then
            sound:setActivated(false);
            sound:setActivated(true);
            shackDoorVanishTimer = SHACK_DOOR_VANISH_DELAY;
            do return end;
        end
    end
    shackDoorVanishTimer = 0;
    deleteShackDoor();
end

function updateShackDoorVanish(dt)
    if (shackDoorVanishTimer <= 0) then
        do return end;
    end
    shackDoorVanishTimer = shackDoorVanishTimer - dt;
    if (shackDoorVanishTimer <= 0) then
        shackDoorVanishTimer = 0;
        deleteShackDoor();
    end
end

-- The monk (ABILITY_MONK, the golden Buddha of Level27), see MONK in init.lua. Ducking and holding still heals MONK.heal every
-- MONK.interval seconds, but only MONK.healPerLevel energy per visit of a level (resetMonk, every scene) and at most MONK.healPerLevel
-- within MONK.lockTime seconds of play (Session.monkClock / monkWindowStart / monkWindowHealed, they survive the scene change). Each point rises as a golden "+1" above his head (ParticleFxComponent
-- MONK.particleName = "MonkPlusOne" of the player in global.scene, template MonkPlusOne in Particles.particle2, like the SleepZzz letters) and
-- Lax lights up once (emissive colour of his DatablockPbsComponent). 2026-11-23: no GameObjectTitleComponent any more, its text never showed.
local Monk =
{
    -- Seconds ducked in a row.
    duckTime = 0,
    -- ParticleFxComponent of the "+1" (MONK.particleName), found in resetMonk.
    plusOne = nil,
    -- > 0: Lax glows, seconds left.
    flashTimer = 0,
    -- DatablockPbsComponent of the player and his normal emissive colour (read in resetMonk).
    datablock = nil,
    baseEmissive = nil,
    -- Said once per visit of a scene.
    meditateSaid = false,
    fullSaid = false,
    lockedSaid = false,
    -- Energy healed in this visit of the scene, at most MONK.healPerLevel.
    healed = 0,
    -- Blue scroll: seconds left until the used up inner peace flows back, see updateMonkRefill.
    refillTimer = 0,
    -- The bar top left (MindfulnessWindow, MindfulnessText, MindfulnessProgress of the MainGameObject in global.scene), found in resetMonk.
    barWindow = nil,
    barText = nil,
    barProgress = nil,
    barShown = false,
    -- Seconds the bar still stays after he stood up.
    barTimer = 0,
    barPercent = -1,
    -- The caption shows whether it refills (nil = not set yet).
    barRefilling = nil,
    -- The round clock next to the bar (MyGuiSpriteComponent MONK.spinnerName of the MainGameObject in global.scene), found in resetMonk.
    -- Up while he has to wait until he can recharge again, see updateMonkSpinner.
    spinner = nil,
    spinnerShown = false,
    spinnerFrame = -1
};

-- One "+1" rises from the head. Restarted for every point: the burst emits exactly one, PlayTime ends before the next point.
local function playMonkPlusOne()
    if (nil == Monk.plusOne) then
        do return end;
    end
    if (true == Monk.plusOne:isActivated()) then
        Monk.plusOne:setActivated(false);
    end
    Monk.plusOne:setActivated(true);
end

-- strength 1: full MONK.flashColor, 0: his normal emissive colour.
local function setMonkFlash(strength)
    if (nil == Monk.datablock or nil == Monk.baseEmissive) then
        do return end;
    end
    local base = Monk.baseEmissive;
    local flash = MONK.flashColor;
    Monk.datablock:setEmissiveColor(Vector3(base.x + (flash[1] - base.x) * strength,
                                            base.y + (flash[2] - base.y) * strength,
                                            base.z + (flash[3] - base.z) * strength));
end

function resetMonk()
    -- Still glowing from before (e.g. resetPiano): give him his colour back before it is read again.
    if (Monk.flashTimer > 0) then
        setMonkFlash(0);
    end
    Monk.duckTime = 0;
    Monk.flashTimer = 0;
    Monk.meditateSaid = false;
    Monk.fullSaid = false;
    Monk.lockedSaid = false;
    Monk.healed = 0;
    Monk.refillTimer = MONK.refillTime;
    Monk.plusOne = nil;
    Monk.datablock = nil;
    Monk.baseEmissive = nil;

    -- The bar is global (global.scene): hidden at every scene change, also when it was up.
    if (nil ~= Monk.barWindow) then
        Monk.barWindow:setActivated(false);
    end
    Monk.barWindow = nil;
    Monk.barText = nil;
    Monk.barProgress = nil;
    Monk.barShown = false;
    Monk.barTimer = 0;
    Monk.barPercent = -1;
    Monk.barRefilling = nil;
    if (nil ~= mainGameObject) then
        Monk.barWindow = mainGameObject:getMyGUIWindowComponentFromName("MindfulnessWindow");
        Monk.barText = mainGameObject:getMyGUITextComponentFromName("MindfulnessText");
        Monk.barProgress = mainGameObject:getMyGUIProgressBarComponentFromName("MindfulnessProgress");
        if (nil == Monk.barWindow) then
            log("[Monk] The MyGUIWindowComponent 'MindfulnessWindow' of the MainGameObject is missing in global.scene, no mindfulness bar.");
        else
            Monk.barWindow:setActivated(false);
        end
    end

    -- The round clock: global as well, hidden at every scene change.
    if (nil ~= Monk.spinner) then
        Monk.spinner:setActivated(false);
    end
    Monk.spinner = nil;
    Monk.spinnerShown = false;
    Monk.spinnerFrame = -1;
    if (nil ~= mainGameObject) then
        Monk.spinner = mainGameObject:getMyGuiSpriteComponentFromName(MONK.spinnerName);
        if (nil == Monk.spinner) then
            log("[Monk] The MyGuiSpriteComponent '" .. MONK.spinnerName .. "' of the MainGameObject is missing in global.scene, no mindfulness clock.");
        else
            Monk.spinner:setActivated(false);
        end
    end

    if (nil ~= prehistoricLax) then
        Monk.plusOne = prehistoricLax:getParticleFxComponentFromName(MONK.particleName);
        if (nil == Monk.plusOne) then
            log("[Monk] The ParticleFxComponent '" .. MONK.particleName .. "' of the player is missing in global.scene, no +1 above his head.");
        end
        Monk.datablock = prehistoricLax:getDatablockPbsComponent();
        if (nil ~= Monk.datablock) then
            Monk.baseEmissive = Monk.datablock:getEmissiveColor();
        end
    end
end

-- A blow of the player or a hit he takes breaks the meditation: MONK.calmTime seconds without meditating (see isMonkCalm).
function interruptMonk()
    Monk.duckTime = 0;
    Monk.calmTimer = MONK.calmTime;
end

-- Meditating needs calm: standing still, no living enemy close by (also not the one he stands on, e.g. the brachiosaurus) and no fight
-- in the last MONK.calmTime seconds.
local function isMonkCalm()
    if ((Monk.calmTimer or 0) > 0) then
        return false;
    end
    local physics = prehistoricLax:getPhysicsActiveComponent();
    if (nil ~= physics and physics:getVelocity():length() > MONK.calmSpeed) then
        return false;
    end
    local playerPosition = prehistoricLax:getPosition();
    local controller = AppStateManager:getGameObjectController();
    -- Attention: the table from C++ starts at index 0, so pairs.
    local enemies = controller:getGameObjectsFromCategory("Enemy");
    for key, enemyObject in pairs(enemies) do
        local enemy = controller:castGameObject(enemyObject);
        if (nil ~= enemy and enemy:getPosition():distance(playerPosition) < MONK.calmEnemyDistance) then
            local profile = getEnemyProfile(enemy:getTagName());
            -- Eggs, stones, spears etc. (no real enemy, experience 1) do not count.
            if (nil ~= profile and (profile.experience or 0) > 1) then
                return false;
            end
        end
    end
    return true;
end

local function isMonkMeditating()
    if (nil == animationBlender or nil == playerController or nil == prehistoricLax) then
        return false;
    end
    -- The pickup plays the duck animation too, but that is no meditation.
    if (true == playerController:isInState("PickupState")) then
        return false;
    end
    if (false == animationBlender:isAnimationActive(AnimationBlender.ANIM_DUCK)) then
        return false;
    end
    return true == isMonkCalm();
end

-- The 'lockTime' window over all scenes: true if MONK.healPerLevel was already healed within the last MONK.lockTime seconds of play.
-- An expired window is emptied here; the next heal starts a new one.
local function isMonkLocked()
    if (nil ~= Session.monkWindowStart and Session.monkClock - Session.monkWindowStart >= MONK.lockTime) then
        Session.monkWindowStart = nil;
        Session.monkWindowHealed = 0;
    end
    return (Session.monkWindowHealed or 0) >= getMonkHealBudget();
end

-- Nothing left to heal: the budget of this visit or of the MONK.lockTime window is used up.
local function isMonkExhausted()
    return Monk.healed >= getMonkHealBudget() or true == isMonkLocked();
end

-- The blue scroll of mindfulness (hasMonkRefill in init.lua): MONK.refillTime seconds of play after the inner peace is used up, it flows
-- back in the same level, the budget of the visit AND of the lockTime window is full again. Again and again. Lax says it, so the player
-- does not forget that it works.
local function updateMonkRefill(dt)
    if (false == isWorldFlagSet(ABILITY_MONK) or false == hasMonkRefill() or false == isMonkExhausted()) then
        Monk.refillTimer = MONK.refillTime;
        do return end;
    end
    Monk.refillTimer = Monk.refillTimer - dt;
    if (Monk.refillTimer > 0) then
        do return end;
    end
    Monk.refillTimer = MONK.refillTime;
    Monk.healed = 0;
    Session.monkWindowStart = nil;
    Session.monkWindowHealed = 0;
    Monk.fullSaid = false;
    Monk.lockedSaid = false;
    log("[Monk] Inner peace flowed back (blue scroll)");
    say(MONK.refillLine);
end

-- Shows or hides the mindfulness bar, only on a change (setActivated waits for the render thread).
local function showMonkBar(show)
    if (show == Monk.barShown or nil == Monk.barWindow) then
        do return end;
    end
    Monk.barShown = show;
    Monk.barWindow:setActivated(show);
    Monk.barPercent = -1;
    Monk.barRefilling = nil;
end

-- The bar top left like the air under water: up while he meditates (and MONK.barShowTime after), it shows what is left of the budget and
-- goes down with every healed point. Used up with the blue scroll, it fills up until the inner peace flows back (caption "Recharging").
local function updateMonkBar(dt, meditating)
    if (true == meditating) then
        Monk.barTimer = MONK.barShowTime;
    elseif (Monk.barTimer > 0) then
        Monk.barTimer = Monk.barTimer - dt;
    end
    local show = Monk.barTimer > 0;
    showMonkBar(show);
    if (false == show or nil == Monk.barProgress) then
        do return end;
    end

    local refilling = true == hasMonkRefill() and true == isMonkExhausted();
    local percent = 0;
    if (true == refilling) then
        percent = math.floor((1 - Monk.refillTimer / MONK.refillTime) * 100 + 0.5);
    else
        local budget = getMonkHealBudget();
        local left = math.min(budget - Monk.healed, budget - (Session.monkWindowHealed or 0));
        percent = math.floor(math.max(0, left) * 100 / budget + 0.5);
    end
    if (refilling ~= Monk.barRefilling) then
        Monk.barRefilling = refilling;
        if (nil ~= Monk.barText) then
            if (true == refilling) then
                Monk.barText:setCaption(tr(MONK.barRefillCaption));
            else
                Monk.barText:setCaption(tr(MONK.barCaption));
            end
        end
    end
    if (percent ~= Monk.barPercent) then
        Monk.barPercent = percent;
        Monk.barProgress:setValue(percent);
    end
end

-- How much of the wait until he can recharge again is over (0..1), nil: nothing to wait for. With the blue scroll the refill in the same
-- level, otherwise the MONK.lockTime window over all scenes. A budget used up only in this visit (window already over) has no clock: it
-- comes back with the next level.
local function getMonkWaitProgress()
    if (false == isWorldFlagSet(ABILITY_MONK)) then
        return nil;
    end
    if (true == hasMonkRefill() and true == isMonkExhausted()) then
        return 1 - Monk.refillTimer / MONK.refillTime;
    end
    if (true == isMonkLocked() and nil ~= Session.monkWindowStart) then
        return (Session.monkClock - Session.monkWindowStart) / MONK.lockTime;
    end
    return nil;
end

-- The round clock (SpriteRevealSpinner, MONK.spinnerFrames tiles): full when the wait begins, it empties clockwise and is gone as soon as
-- he can recharge again. The frame is set by hand (Speed 0 in the component), only on a change.
local function updateMonkSpinner()
    if (nil == Monk.spinner) then
        do return end;
    end
    local progress = getMonkWaitProgress();
    if (nil == progress) then
        if (true == Monk.spinnerShown) then
            Monk.spinnerShown = false;
            Monk.spinnerFrame = -1;
            Monk.spinner:setActivated(false);
        end
        do return end;
    end
    if (false == Monk.spinnerShown) then
        Monk.spinnerShown = true;
        Monk.spinnerFrame = -1;
        -- First on: setActivated sets the frame back to the start.
        Monk.spinner:setActivated(true);
    end
    local frameCount = Monk.spinner:getFrameCount();
    if (frameCount <= 0) then
        frameCount = MONK.spinnerFrames;
    end
    local frame = math.floor(math.max(0, math.min(1, progress)) * frameCount);
    if (frame > frameCount - 1) then
        frame = frameCount - 1;
    end
    if (frame ~= Monk.spinnerFrame) then
        Monk.spinnerFrame = frame;
        Monk.spinner:setCurrentFrame(frame);
    end
end

function updateMonk(dt)
    -- Play time of the lock, counts in every scene (only while this player script runs, so menus and pauses do not count).
    Session.monkClock = (Session.monkClock or 0) + dt;
    if ((Monk.calmTimer or 0) > 0) then
        Monk.calmTimer = Monk.calmTimer - dt;
    end

    updateMonkRefill(dt);
    -- Not while a scene locks the items (the stampede of Level42): ducking is the dodge there, not a meditation.
    local ducking = true == isWorldFlagSet(ABILITY_MONK) and true == isMonkMeditating() and getEnergy() > 0 and (nil == ItemLock or nil == ItemLock.lines);
    -- A short duck is no meditation: he has to stay down MONK.startTime seconds before the first point comes.
    if (true == ducking) then
        Monk.meditateTime = (Monk.meditateTime or 0) + dt;
    else
        Monk.meditateTime = 0;
    end
    local meditating = true == ducking and Monk.meditateTime >= MONK.startTime;
    updateMonkBar(dt, meditating);
    updateMonkSpinner();

    if (Monk.flashTimer > 0) then
        Monk.flashTimer = Monk.flashTimer - dt;
        if (Monk.flashTimer <= 0) then
            Monk.flashTimer = 0;
            setMonkFlash(0);
        else
            -- Bright at once, then quickly back (squared), so it looks like a short blink.
            local strength = Monk.flashTimer / MONK.flashTime;
            setMonkFlash(strength * strength);
        end
    end

    if (false == meditating) then
        Monk.duckTime = 0;
        do return end;
    end

    Monk.duckTime = Monk.duckTime + dt;
    if (Monk.duckTime < MONK.interval) then
        do return end;
    end
    Monk.duckTime = Monk.duckTime - MONK.interval;

    -- Used up in this level: once the line, then nothing until the next level. The budget grows with the scrolls of mindfulness.
    local healBudget = getMonkHealBudget();
    if (Monk.healed >= healBudget) then
        if (false == Monk.fullSaid) then
            Monk.fullSaid = true;
            say(MONK.fullLine);
        end
        do return end;
    end

    -- Already full: nothing to heal, nothing used up.
    local currentEnergy = getEnergy();
    local maxEnergy = getMaxEnergy(getLevel());
    if (currentEnergy >= maxEnergy) then
        do return end;
    end

    -- Used up within the last MONK.lockTime seconds (e.g. in the level before): wait, no matter which level.
    if (true == isMonkLocked()) then
        if (false == Monk.lockedSaid) then
            Monk.lockedSaid = true;
            say(MONK.lockedLine);
        end
        do return end;
    end

    local windowHealed = Session.monkWindowHealed or 0;
    local heal = math.min(MONK.heal, healBudget - Monk.healed, healBudget - windowHealed, maxEnergy - currentEnergy);
    if (nil == Session.monkWindowStart) then
        Session.monkWindowStart = Session.monkClock;
    end
    Session.monkWindowHealed = windowHealed + heal;
    Monk.healed = Monk.healed + heal;
    setEnergy(currentEnergy + heal);
    playMonkPlusOne();
    Monk.flashTimer = MONK.flashTime;
    setMonkFlash(1);
    if (false == Monk.meditateSaid) then
        Monk.meditateSaid = true;
        say(MONK.meditateLine);
    end
end

-- The hints of the amulet of perception (PERCEPTION_HINTS): Lax speaks once per visit of the scene, as soon as he comes close to such a
-- point of interest. Key: game object id. Emptied in disconnect, so the next visit has the hints again.
local perceptionHintsSaid = {};

function resetPerceptionHints()
    perceptionHintsSaid = {};
end

function updatePerceptionHints()
    if (nil == prehistoricLax or false == isWorldFlagSet(ABILITY_PERCEPTION)) then
        do return end;
    end
    local playerPosition = prehistoricLax:getPosition();
    for i = 1, #pointsOfInterest do
        local pointOfInterest = pointsOfInterest[i];
        local id = pointOfInterest:getId();
        local lines = PERCEPTION_HINTS[getInteractionTag(pointOfInterest)];
        -- A taken bolt is only hidden for a moment before it is deleted, it must not talk any more. A hidden one (HideOnConnect, e.g. the
        -- bolt of Emma's song in Level27 before the song was played) does not talk either: Lax would talk about something nobody sees.
        if (nil ~= lines and type(lines) == "table" and true ~= perceptionHintsSaid[id] and true ~= takenEnergyItems[id]
            and true == pointOfInterest:isVisible() and false == isPianoRewardLocked(pointOfInterest:getName())) then
            local position = pointOfInterest:getPosition();
            if (math.abs(position.x - playerPosition.x) <= PERCEPTION_HINTS.radius and math.abs(position.y - playerPosition.y) <= PERCEPTION_HINTS.height) then
                perceptionHintsSaid[id] = true;
                sayLines(lines);
            end
        end
    end
end

-- Called in connect. A scene without the piano body simply has no piano.
function initPiano()
    pianoSheetRestorePending = true;
    shackDoorVanishTimer = 0;
    PlayerPiano.setup(
    {
        inputDevice = inputDeviceComponent,
        cameraComponent = cameraComponent,
        say = function(text)
            say(text);
        end,
        sayLines = function(lines)
            sayLines(lines);
        end,
        solved = function()
            openShackDoor(true);
        end,
        ducklings = function()
            showPianoBolt();
        end
    });
    resetMonk();
end

function resetPiano()
    PlayerPiano.reset();
    resetMonk();
end

PianoState["enter"] = function(gameObject)
    stopAttack();
    playerController:lockMovement("piano", true);
    holdPlayerInPlace();
    playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, 0, 0));
    animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);

    pianoTargetOrientation = nil;
    local pianoBody = PlayerPiano.getBody();
    if (nil ~= pianoBody) then
        pianoTargetOrientation = getReadTargetOrientation(pianoBody);
    end

    -- Mouse and touch (Steam Deck) tap the keys.
    PointerManager:showMouse(true);
    PlayerPiano.open();
    say(PIANO.hint);
end

PianoState["execute"] = function(gameObject, dt)
    animationBlender:addTime(dt * playerController:getAnimationSpeed() / animationBlender:getLength(), "PlayerControllerJumpNRunComponent");

    -- Every frame, like in ReadState: the turn goes on a bit each frame and releases the omega once he looks at the piano.
    if (nil ~= pianoTargetOrientation) then
        playerController:getPhysicsComponent():applyOmegaForceRotateTo(pianoTargetOrientation, Vector3(0, 1, 0), Reading.TURN_STRENGTH);
    end
    holdPlayerInPlace();

    PlayerPiano.update(dt);
    if (true == PlayerPiano.wantsExit()) then
        playerController:requestPreviousState();
    end
end

PianoState["exit"] = function(gameObject)
    PlayerPiano.close();
    pianoTargetOrientation = nil;

    -- On a scene change the state is left from the C++ disconnect, after the disconnect of this script, see RagDollState.
    if (nil == playerController) then
        do return end;
    end

    -- Attention: the omega is LATCHED by the physics, see ReadState exit.
    playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, 0, 0));
    playerController:lockMovement("piano", false);
    PointerManager:showMouse(false);

    -- A key was played with gamepad A (jump): the player must not jump, until it is released, see UiRelease.
    if (true == inputDeviceComponent:isActionDown(NOWA_A_JUMP)) then
        playerController:lockMovement("ui", true);
        UiRelease.waitForJumpRelease = true;
    end
end

---------------------------------------------------------------------------------------------------
-- The sun wheel of the pyramid ('Use' on the socket, LevelX1 for now), see PYRAMID_PUZZLES in init.lua
--
-- The logic lives in PyramidPuzzle.lua: the crystal, the wheel, the roof and the laser. Like at the piano the player stands still
-- while he turns the wheel and looks at it. Left / right turn it one notch, A presses the stone (checks the turns and ends it),
-- B lets go. A hit ends it too (KnockbackState).
---------------------------------------------------------------------------------------------------

DialState = { };

-- The orientation towards the wheel, set in enter.
local dialTargetOrientation = nil;

-- Called in connect. A scene without an entry in PYRAMID_PUZZLES simply has no pyramid.
function initPyramidPuzzle()
    PyramidPuzzle.setup(
    {
        player = prehistoricLax,
        inputDevice = inputDeviceComponent,
        say = function(text)
            say(text);
        end,
        sayLines = function(lines)
            sayLines(lines);
        end,
        hitPlayer = function(sourcePosition, profile)
            hitPlayer(sourcePosition, profile);
        end,
        impact = function(strength)
            followCamera2DComponent:impact(strength);
        end
    });
end

function resetPyramidPuzzle()
    PyramidPuzzle.reset();
end

function updatePyramidPuzzle(dt)
    PyramidPuzzle.update(dt);
end

-- The actions of the podest and the socket (CLICK2POINT_INTERACTIONS / CLICK2POINT_USE_ITEM). Returns false for any other action.
function handlePyramidAction(actionName)
    if (false == PyramidPuzzle.isAction(actionName)) then
        return false;
    end
    if ("dial" == PyramidPuzzle.handleAction(actionName)) then
        setUiMode(false);
        playerController:requestState("DialState");
    end
    return true;
end

DialState["enter"] = function(gameObject)
    stopAttack();
    playerController:lockMovement("dial", true);
    holdPlayerInPlace();
    playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, 0, 0));
    animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);

    dialTargetOrientation = nil;
    local disk = PyramidPuzzle.getDisk();
    if (nil ~= disk) then
        dialTargetOrientation = getReadTargetOrientation(disk);
    end

    -- Mouse and touch (Steam Deck): a tap left / right turns, in the middle presses the stone.
    PointerManager:showMouse(true);
    PyramidPuzzle.open();
    local config = PYRAMID_PUZZLES[AppStateManager:getGameProgressModule():getCurrentSceneName() or ""];
    if (nil ~= config) then
        say(config.lines.dialHint);
    end
end

DialState["execute"] = function(gameObject, dt)
    animationBlender:addTime(dt * playerController:getAnimationSpeed() / animationBlender:getLength(), "PlayerControllerJumpNRunComponent");

    -- Every frame, like in ReadState: the turn goes on a bit each frame and releases the omega once he looks at the wheel.
    if (nil ~= dialTargetOrientation) then
        playerController:getPhysicsComponent():applyOmegaForceRotateTo(dialTargetOrientation, Vector3(0, 1, 0), Reading.TURN_STRENGTH);
    end
    holdPlayerInPlace();

    PyramidPuzzle.updateDial(dt);
    if (true == PyramidPuzzle.wantsExit()) then
        playerController:requestPreviousState();
    end
end

DialState["exit"] = function(gameObject)
    PyramidPuzzle.close();
    dialTargetOrientation = nil;

    -- On a scene change the state is left from the C++ disconnect, after the disconnect of this script, see RagDollState.
    if (nil == playerController) then
        do return end;
    end

    -- Attention: the omega is LATCHED by the physics, see ReadState exit.
    playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, 0, 0));
    playerController:lockMovement("dial", false);
    PointerManager:showMouse(false);

    -- The stone was pressed with gamepad A (jump): the player must not jump, until it is released, see UiRelease.
    if (true == inputDeviceComponent:isActionDown(NOWA_A_JUMP)) then
        playerController:lockMovement("ui", true);
        UiRelease.waitForJumpRelease = true;
    end
end

---------------------------------------------------------------------------------------------------
-- Turning a big wheel (DarkMachine in Level39, more machines later). The machine script drives it (no input of its own):
--   _G.startWheelTurn(target)   Lax stands still and turns towards the target (like at the pyramid wheel, DialState), idle.
--   _G.setWheelTurning(true)    he turns the wheel with both arms (clip "Boy 1 Turn Wheel", ANIM_ACTION_3, looped), false = idle again.
--   _G.stopWheelTurn()          back to walking.
-- A hit ends it (KnockbackState), stopWheelTurn then does nothing. The clip is only registered if the skeleton has it.
---------------------------------------------------------------------------------------------------

WheelState = { };

WheelTurn =
{
    target = nil,
    targetOrientation = nil,
    turning = false,
    hasClip = false
};

local function blendWheelAnimation()
    if (true == WheelTurn.turning and true == WheelTurn.hasClip) then
        animationBlender:blend5(AnimationBlender.ANIM_ACTION_3, AnimationBlender.BLEND_WHILE_ANIMATING, 0.25, true);
    else
        animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.25, true);
    end
end

local function startWheelTurn(target)
    if (nil == playerController) then
        do return end;
    end
    WheelTurn.target = target;
    WheelTurn.turning = false;
    if (true == playerController:isInState("WheelState")) then
        blendWheelAnimation();
        do return end;
    end
    playerController:requestState("WheelState");
end

local function setWheelTurning(turning)
    WheelTurn.turning = turning;
    if (nil ~= playerController and true == playerController:isInState("WheelState")) then
        blendWheelAnimation();
    end
end

local function stopWheelTurn()
    WheelTurn.turning = false;
    WheelTurn.target = nil;
    if (nil ~= playerController and true == playerController:isInState("WheelState")) then
        playerController:requestPreviousState();
    end
end

_G.startWheelTurn = startWheelTurn;
_G.setWheelTurning = setWheelTurning;
_G.stopWheelTurn = stopWheelTurn;

WheelState["enter"] = function(gameObject)
    stopAttack();
    playerController:lockMovement("wheel", true);
    holdPlayerInPlace();
    playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, 0, 0));
    WheelTurn.targetOrientation = nil;
    if (nil ~= WheelTurn.target) then
        WheelTurn.targetOrientation = getReadTargetOrientation(WheelTurn.target);
    end
    blendWheelAnimation();
end

WheelState["execute"] = function(gameObject, dt)
    animationBlender:addTime(dt * playerController:getAnimationSpeed() / animationBlender:getLength(), "PlayerControllerJumpNRunComponent");
    -- Every frame, like in DialState: the turn goes on a bit each frame.
    if (nil ~= WheelTurn.targetOrientation) then
        playerController:getPhysicsComponent():applyOmegaForceRotateTo(WheelTurn.targetOrientation, Vector3(0, 1, 0), Reading.TURN_STRENGTH);
    end
    holdPlayerInPlace();
end

WheelState["exit"] = function(gameObject)
    WheelTurn.targetOrientation = nil;
    WheelTurn.turning = false;
    -- On a scene change the state is left from the C++ disconnect, after the disconnect of this script, see RagDollState.
    if (nil == playerController) then
        do return end;
    end
    -- Attention: the omega is LATCHED by the physics, see ReadState exit.
    playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, 0, 0));
    playerController:lockMovement("wheel", false);
end

---------------------------------------------------------------------------------------------------
-- Boredom (like the units in Warcraft 2): stands Lax still for BOREDOM.firstDelay seconds without any input, he does
-- something on his own: a clip (look back, look to the side, wave, fight stance, ...) and a funny line (BOREDOM.acts in init.lua, with
-- voice over: the lines are in German.txt). The acts come in a shuffled order and none repeats before all were played. Then again after
-- BOREDOM.repeatDelayMin .. Max seconds, as long as he still stands there.
-- Any input ends it at once (BoredState -> back to walking). Only from the walking state, on the ground, not in the UI / map, not while
-- someone talks and not while a script holds the player (setBoredomBlocked, e.g. the DarkMachine sequence in Level39).
---------------------------------------------------------------------------------------------------

BoredState = { };

-- A table and no new locals (local limit of the main chunk, upvalues of connect).
-- timer: seconds he stands still, delay: when the next act comes, bag: the acts not yet played (indices of BOREDOM.acts),
-- act: the running act, actTime: how long it runs, clipTime: until then the clip plays, blockers: scripts that hold the player.
Boredom = { timer = 0, delay = nil, bag = {}, act = nil, actTime = 0, clipTime = 0, time = 0, blockers = {} };

-- The clip names of BOREDOM.acts -> AnimIDs (registered in connect, the optional ones only if the skeleton has the clip).
-- Built on first use: the engine constants are read at run time, like everywhere else in this file.
function Boredom.getClips()
    if (nil == Boredom.clips) then
        Boredom.clips =
        {
            Idle = AnimationBlender.ANIM_IDLE_1,
            TurnLeft = AnimationBlender.ANIM_IDLE_2,
            TurnRight = AnimationBlender.ANIM_IDLE_3,
            LookBack = AnimationBlender.ANIM_IDLE_4,
            LookSide = AnimationBlender.ANIM_NO_IDEA,
            FightStance = AnimationBlender.ANIM_IDLE_5,
            Wave = AnimationBlender.ANIM_GREETINGS,
            Vomit = AnimationBlender.ANIM_ACTION_2
        };
    end
    return Boredom.clips;
end

-- The input actions that end the boredom (and keep it from starting).
function Boredom.getActions()
    if (nil == Boredom.actions) then
        Boredom.actions = { NOWA_A_LEFT, NOWA_A_RIGHT, NOWA_A_UP, NOWA_A_DOWN, NOWA_A_JUMP, NOWA_A_ATTACK_1, NOWA_A_ATTACK_2, NOWA_A_ACTION,
            NOWA_A_USE, NOWA_A_INVENTORY, NOWA_A_MAP };
    end
    return Boredom.actions;
end

-- Other scripts (modules of their own) hold the player without leaving the walking state, e.g. DarkMachine.lua while Luizius is at work.
-- No boredom while any owner blocks it.
function setBoredomBlocked(owner, blocked)
    if (true == blocked) then
        Boredom.blockers[owner] = true;
    else
        Boredom.blockers[owner] = nil;
    end
end
_G.setBoredomBlocked = setBoredomBlocked;

function Boredom.isAnyInput()
    if (nil == inputDeviceComponent) then
        return true;
    end
    local actions = Boredom.getActions();
    for i = 1, #actions do
        if (true == inputDeviceComponent:isActionDown(actions[i])) then
            return true;
        end
    end
    return false;
end

function Boredom.canGetBored()
    if (nil == playerController or nil == prehistoricLax or nil == BOREDOM) then
        return false;
    end
    if (nil ~= next(Boredom.blockers)) then
        return false;
    end
    if (false == playerController:isInState("WalkingStateJumpNRun") or true == isUiModeActive or true == isMapViewOpen()) then
        return false;
    end
    if (true == isPlayerAirborne() or true == Boredom.isAnyInput()) then
        return false;
    end
    if (true == speechBubbleComponent:isActivated() or true == isNpcTalking()) then
        return false;
    end
    local velocity = prehistoricLax:getPhysicsActiveComponent():getVelocity();
    return math.abs(velocity.x) <= BOREDOM.maxSpeed and math.abs(velocity.y) <= BOREDOM.maxSpeed;
end

-- The next act: from the shuffled bag, a new bag when it is empty (the last act of the old bag does not come first again).
function Boredom.pickBoredAct()
    if (0 == #Boredom.bag) then
        for i = 1, #BOREDOM.acts do
            Boredom.bag[i] = i;
        end
        for i = #Boredom.bag, 2, -1 do
            local j = math.random(1, i);
            Boredom.bag[i], Boredom.bag[j] = Boredom.bag[j], Boredom.bag[i];
        end
        if (#Boredom.bag > 1 and Boredom.bag[#Boredom.bag] == Boredom.lastIndex) then
            Boredom.bag[1], Boredom.bag[#Boredom.bag] = Boredom.bag[#Boredom.bag], Boredom.bag[1];
        end
    end
    local index = table.remove(Boredom.bag);
    Boredom.lastIndex = index;
    return BOREDOM.acts[index];
end

-- Called every frame from update.
function updateBoredom(dt)
    if (false == Boredom.canGetBored()) then
        Boredom.timer = 0;
        Boredom.delay = nil;
        do return end;
    end
    if (nil == Boredom.delay) then
        Boredom.delay = BOREDOM.firstDelay;
    end
    Boredom.timer = Boredom.timer + dt;
    if (Boredom.timer >= Boredom.delay) then
        Boredom.timer = 0;
        Boredom.delay = BOREDOM.repeatDelayMin + math.random() * (BOREDOM.repeatDelayMax - BOREDOM.repeatDelayMin);
        playerController:requestState("BoredState");
    end
end

BoredState["enter"] = function(gameObject)
    Boredom.act = Boredom.pickBoredAct();
    Boredom.time = 0;
    local animationId = Boredom.getClips()[Boredom.act.clip];
    if (nil == animationId or false == animationBlender:hasAnimation(animationId)) then
        animationId = AnimationBlender.ANIM_IDLE_1;
    end
    Boredom.clipTime = Boredom.act.time or 2.0;
    animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, 0.3, true == Boredom.act.loop);
    Boredom.actTime = Boredom.clipTime;
    if (nil ~= Boredom.act.line) then
        say(Boredom.act.line);
        Boredom.actTime = math.max(Boredom.actTime, speechDurationFor(Boredom.act.line));
    end
end

BoredState["execute"] = function(gameObject, dt)
    animationBlender:addTime(dt * playerController:getAnimationSpeed() / animationBlender:getLength(), "PlayerControllerJumpNRunComponent");
    -- Any input: back to walking at once (the line may still finish in the bubble).
    if (true == Boredom.isAnyInput()) then
        playerController:requestPreviousState();
        do return end;
    end
    local clipRunning = Boredom.time < Boredom.clipTime;
    Boredom.time = Boredom.time + dt;
    if (true == clipRunning and Boredom.time >= Boredom.clipTime) then
        animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.3, true);
    end
    if (Boredom.time >= Boredom.actTime) then
        playerController:requestPreviousState();
    end
end

BoredState["exit"] = function(gameObject)
    Boredom.act = nil;
    Boredom.timer = 0;
    -- On a scene change the state is left from the C++ disconnect, after the disconnect of this script, see RagDollState.
    if (nil == animationBlender) then
        do return end;
    end
    animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
end

---------------------------------------------------------------------------------------------------
-- Lava: water objects with the TagName LAVA_TAG_NAME (init.lua). Without the fire talisman (ABILITY_FIRE_TALISMAN) they burn: LAVA_HIT
-- and up out of it. hitPlayer only hurts again after the invulnerable time, so standing in it costs LAVA_HIT again and again.
-- Attention: checked here with the box of the water object and not in the buoyancy callbacks of Water.lua (Newton threads).
---------------------------------------------------------------------------------------------------

LavaContact = { pools = {}, warned = false };

-- Called in connect: the lava of the scene.
function initLava()
    LavaContact.pools = {};
    LavaContact.warned = false;
    local objects = AppStateManager:getGameObjectController():getGameObjectsFromTagName(LAVA_TAG_NAME);
    if (nil == objects) then
        do return end;
    end
    for key, object in pairs(objects) do
        LavaContact.pools[#LavaContact.pools + 1] = AppStateManager:getGameObjectController():castGameObject(object);
    end
    if (#LavaContact.pools > 0) then
        log("[PrehistoricLax] Lava pools: " .. tostring(#LavaContact.pools));
    end
end

function resetLava()
    LavaContact.pools = {};
end

---------------------------------------------------------------------------------------------------
-- Under water, see DIVING in init.lua. The head of the player (position + DIVING.headHeight) below the surface of a pool takes the air,
-- the bar top left (OxygenWindow, OxygenProgress in global.scene) shows it, with no air left he drowns. Waterfalls ('Flow Speed' > 0) and
-- the lava are no pools. The diving goggles (DIVING.gogglesName, on the head bone by the TagPointComponent DivingGogglesOnHead of the
-- player) are put on with 'Use' and come off at every scene change: with them on no air is taken and no bar is shown.
-- Attention: checked here with the box of the water object like the lava, not in the buoyancy callbacks of Water.lua (Newton threads).
---------------------------------------------------------------------------------------------------

Diving = { pools = {}, goggles = nil, gogglesOn = false, air = 0, window = nil, progress = nil, shown = false, shownPercent = -1, warned = false, drowned = false, hasDived = false };

-- Called in connect: the pools of the scene, the HUD and the goggles (off).
function initDiving()
    Diving.pools = {};
    Diving.air = DIVING.airTime;
    Diving.shown = false;
    Diving.shownPercent = -1;
    Diving.warned = false;
    Diving.drowned = false;
    Diving.hasDived = false;

    local objects = AppStateManager:getGameObjectController():getGameObjectsFromComponent("WaterVolumeComponent");
    if (nil ~= objects) then
        for key, object in pairs(objects) do
            local water = AppStateManager:getGameObjectController():castGameObject(object);
            local waterVolume = water:getWaterVolumeComponent();
            if (LAVA_TAG_NAME ~= water:getTagName() and nil ~= waterVolume and waterVolume:getFlowSpeed() <= 0.0) then
                Diving.pools[#Diving.pools + 1] = water;
            end
        end
    end
    if (#Diving.pools > 0) then
        log("[PrehistoricLax] Diving pools: " .. tostring(#Diving.pools));
    end

    Diving.window = mainGameObject:getMyGUIWindowComponentFromName("OxygenWindow");
    Diving.progress = mainGameObject:getMyGUIProgressBarComponentFromName("OxygenProgress");
    local text = mainGameObject:getMyGUITextComponentFromName("OxygenText");
    if (nil ~= text) then
        text:setCaption(tr("Air"));
    end
    if (nil ~= Diving.window) then
        Diving.window:setActivated(false);
    end

    -- A new scene: the goggles are off (HideOnConnect of the game object hides them).
    Diving.goggles = AppStateManager:getGameObjectController():getGameObjectFromName(DIVING.gogglesName);
    Diving.gogglesOn = false;
end

function resetDiving()
    -- Hidden again: the goggles are a global game object with a fixed place, in the editor it would stand in the middle of every level
    -- (Visible false in global.scene). Only setDivingGogglesOn shows them, on the head.
    if (true == Diving.gogglesOn and nil ~= Diving.goggles) then
        Diving.goggles:setVisible(false);
    end
    Diving.pools = {};
    Diving.goggles = nil;
    Diving.gogglesOn = false;
    Diving.window = nil;
    Diving.progress = nil;
    Diving.hasDived = false;
end

function setDivingGogglesOn(on)
    Diving.gogglesOn = on;
    if (nil ~= Diving.goggles) then
        Diving.goggles:setVisible(on);
    end
    log("[PrehistoricLax] Diving goggles on: " .. tostring(on));
end

-- Shows or hides the air bar, only on a change (setActivated waits for the render thread).
local function showAirBar(show)
    if (show == Diving.shown or nil == Diving.window) then
        do return end;
    end
    Diving.shown = show;
    Diving.window:setActivated(show);
    Diving.shownPercent = -1;
end

local function isHeadUnderWater()
    local position = prehistoricLax:getPosition();
    local headY = position.y + DIVING.headHeight;
    for i = 1, #Diving.pools do
        local pool = Diving.pools[i];
        local center = pool:getPosition();
        local size = pool:getSize();
        if (math.abs(position.x - center.x) < size.x * 0.5 and headY > center.y - size.y * 0.5) then
            local surfaceY = center.y + size.y * 0.5;
            local surface = pool:getWaterSurface2DComponent();
            if (nil ~= surface) then
                surfaceY = surface:getSurfaceHeightAt(position.x);
            end
            if (headY < surfaceY) then
                return true;
            end
        end
    end
    return false;
end

-- No air left: all energy is gone at once, straight into the ragdoll, like the stone of a trap.
function drownPlayer()
    if (true == isRespawning) then
        do return end;
    end

    Diving.drowned = true;
    stopAttack();
    invulnerableTimer = 0;
    setEnergy(0);
    hurtSound:setActivated(true);
    log("[PrehistoricLax] Player drowned");
    playerController:requestState("RagDollState");
end

function updateDiving(dt)
    if (0 == #Diving.pools or true == Diving.drowned) then
        do return end;
    end

    local underWater = false == Diving.gogglesOn and true == isHeadUnderWater();
    if (true == underWater) then
        Diving.hasDived = true;
    end

    if (true == underWater) then
        Diving.air = Diving.air - dt;
        if (Diving.air <= DIVING.warnTime and false == Diving.warned) then
            Diving.warned = true;
            say(randomLine(DIVING.lowAirLines));
        end
        if (Diving.air <= 0.0) then
            Diving.air = 0.0;
            showAirBar(false);
            drownPlayer();
            do return end;
        end
    elseif (Diving.air < DIVING.airTime) then
        -- Above the water (or with the goggles on) the air comes back.
        Diving.air = math.min(DIVING.airTime, Diving.air + dt * DIVING.airTime / DIVING.refillTime);
        Diving.warned = false;
    end

    -- The bar is shown under water and while the air fills up again above the water. Once it is full again, the bar goes away
    -- (in Level33 it stayed on for good after a short dive, because hasDived kept it until the goggles were put on).
    local show = false == Diving.gogglesOn and (true == underWater or Diving.air < DIVING.airTime);
    showAirBar(show);
    if (true == show and nil ~= Diving.progress) then
        local percent = math.floor(Diving.air * 100 / DIVING.airTime + 0.5);
        if (percent ~= Diving.shownPercent) then
            Diving.shownPercent = percent;
            Diving.progress:setValue(percent);
        end
    end
end

function updateLavaContact()
    if (0 == #LavaContact.pools or true == isWorldFlagSet(ABILITY_FIRE_TALISMAN) or false == canPlayerBeHit()) then
        do return end;
    end

    local position = prehistoricLax:getPosition();
    for i = 1, #LavaContact.pools do
        local pool = LavaContact.pools[i];
        local center = pool:getPosition();
        local size = pool:getSize();
        if (math.abs(position.x - center.x) < size.x * 0.5) then
            local surfaceY = center.y + size.y * 0.5;
            local surface = pool:getWaterSurface2DComponent();
            if (nil ~= surface) then
                surfaceY = surface:getSurfaceHeightAt(position.x);
            end
            if (position.y < surfaceY - LAVA_CONTACT_DEPTH and position.y > center.y - size.y * 0.5 - 1.0) then
                log("[PrehistoricLax] Lava burns the player in: " .. pool:getName());
                hitPlayer(Vector3(position.x, surfaceY - 1.0, position.z), LAVA_HIT);
                if (false == LavaContact.warned) then
                    LavaContact.warned = true;
                    say(LAVA_FIRST_LINE);
                end
                do return end;
            end
        end
    end
end

---------------------------------------------------------------------------------------------------
-- Carrying and throwing objects (category Object, e.g. the crates), see CARRY in init.lua
--
-- The logic lives in PlayerCarry.lua. What is left here are thin forwarders with the old names, so the call sites
-- (performAction, handleVerb, update, connect ...) stay as they were, and the glue that gives PlayerCarry access to the
-- state of this script, which it cannot see.
---------------------------------------------------------------------------------------------------

-- Called in connect.
function initCarry()
    PlayerCarry.setup(
    {
        player = prehistoricLax,
        playerController = playerController,
        inputDevice = inputDeviceComponent,
        animationBlender = animationBlender,
        getFacingSign = function()
            return getFacingSign();
        end,
        isAttacking = function()
            return isAttacking;
        end,
        isEnemyDead = function(enemyId)
            return true == deadEnemies[enemyId];
        end,
        onAttached = function()
            currentPointOfInterest = nil;
        end,
        -- A worn out object broke (CARRY.maxUses): it is deleted at the end of the frame, the lists must forget it now.
        onBroken = function(objectId)
            if (nil ~= currentPointOfInterest and currentPointOfInterest:getId() == objectId) then
                currentPointOfInterest = nil;
            end
            collectPointsOfInterest(objectId);
            padFocusComponent:refreshFocusTargets();
        end,
        -- The bomb does not wear (true), it explodes. See PlayerBomb.lua.
        onThrown = function(object)
            return PlayerBomb.onThrown(object);
        end,
        -- Put down or dropped: the bomb goes back into the pocket.
        onReleased = function(object)
            return PlayerBomb.onReleased(object);
        end,
        playThrowAnimation = function()
            animationBlender:setOverlaySpeed(ATTACK_SPEED);
            animationBlender:setOverlayAnimationForBoneChain1(AnimationBlender.ANIM_ATTACK_1, ATTACK_OVERLAY_BONE, ATTACK_BLEND_IN, false);
    end
    });
end

function isCarrying()
    return PlayerCarry.isCarrying();
end

function getCarriedObjectId()
    return PlayerCarry.getCarriedObjectId();
end

-- Called by PickupState in the middle of the pickup animation (see performAction "carryObject").
function attachCarriedObject(object)
    PlayerCarry.attachCarriedObject(object);
end

-- Called by the action key (reactOnActionPressed). true: the key was used for the carried object, no punch.
function tryThrowCarriedObject()
    return PlayerCarry.tryThrowCarriedObject();
end

-- 'Use' with nothing to use: puts it down in front of the player.
function putDownCarriedObject()
    PlayerCarry.putDownCarriedObject();
end

-- Called every frame in update.
function updateCarry(dt)
    PlayerCarry.update(dt);
end

-- Called in disconnect: the object is set free, so it is not saved hanging at the hand (editor) and is collidable again.
function resetCarry()
    PlayerCarry.reset();
end

---------------------------------------------------------------------------------------------------
-- The teleporters ('Use' on a portal, TagName Teleporter), see TELEPORTERS / TELEPORT in init.lua
--
-- The logic lives in PlayerTeleport.lua: the list of targets, the walk into the portal (the player is the agent of his own
-- AiPathFollowComponent, constraint axis released), the wormhole (CompositorEffectStargateTravelComponent on the GameCamera),
-- the scene change and in the target scene the walk out of its portal (and the stomach). The player has no control meanwhile
-- and can not be hit (canPlayerBeHit only in the walking state).
---------------------------------------------------------------------------------------------------

TeleportState = { };

-- Called in connect.
function initTeleport()
    PlayerTeleport.setup(
    {
        player = prehistoricLax,
        playerController = playerController,
        animationBlender = animationBlender,
        inputDevice = inputDeviceComponent,
        say = function(text)
            say(text);
        end,
        sayLines = function(lines)
            sayLines(lines);
        end
    });
end

-- Called in disconnect.
function resetTeleport()
    PlayerTeleport.reset();
end

-- performAction "useTeleporter".
function useTeleporter(portal)
    if (false == playerController:isInState("WalkingStateJumpNRun")) then
        do return end;
    end
    if (true == isCarrying()) then
        say("I should put this down first. Who knows where it would come out.");
        do return end;
    end
    if (true == PlayerTeleport.startDeparture(portal)) then
        playerController:requestState("TeleportState");
    end
end

-- Called every frame in update: the player has just come out of the portal of this scene.
function updateTeleportArrival()
    if (true == PlayerTeleport.checkArrival()) then
        playerController:requestState("TeleportState");
    end
end

TeleportState["enter"] = function(gameObject)
    stopAttack();
    playerController:lockMovement("teleport", true);
    PlayerTeleport.enter();
end

TeleportState["execute"] = function(gameObject, dt)
    PlayerTeleport.execute(dt);
    if (true == PlayerTeleport.wantsExit()) then
        playerController:requestState("WalkingStateJumpNRun");
    end
end

TeleportState["exit"] = function(gameObject)
    PlayerTeleport.exit();

    -- On a scene change (the trip itself) the state is left from the C++ disconnect, after the disconnect of this script, see RagDollState.
    if (nil == playerController) then
        do return end;
    end

    playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, 0, 0));
    playerController:lockMovement("teleport", false);

    -- "Stay here" was picked with gamepad A (jump): the player must not jump, until it is released, see UiRelease.
    if (true == inputDeviceComponent:isActionDown(NOWA_A_JUMP)) then
        playerController:lockMovement("ui", true);
        UiRelease.waitForJumpRelease = true;
    end
end

---------------------------------------------------------------------------------------------------
-- The shop (Emma in Level38), see SHOP_EMMA in init.lua
--
-- The logic lives in PlayerShop.lua. The shopkeeper script (Level38/EmmaLevel38.lua) calls openShop after its greeting. While the shelf
-- is up the player stands still (ShopState) and the pad focus walks over the shelf. B, the inventory key or a verb button close it.
---------------------------------------------------------------------------------------------------

ShopState = { };

-- Called in connect.
function initShop()
    PlayerShop.setup(
    {
        player = prehistoricLax,
        inventory = inventoryComponent,
        inputDevice = inputDeviceComponent,
        updateHud = function()
            updateHud();
        end,
        -- The sword goes straight into the hand (equipWeapon of the item in SHOP_EMMA).
        equipWeapon = function(name)
            PlayerWeapons.equip(name, true);
        end
    });
end

-- Called in disconnect.
function resetShop()
    PlayerShop.reset();
end

-- For the shopkeeper script: opens the shelf of the shopkeeper (config e.g. SHOP_EMMA). Only from the walking state.
function openShop(keeper, config)
    if (nil == playerController or false == playerController:isInState("WalkingStateJumpNRun")) then
        return false;
    end
    if (true == isCarrying()) then
        putDownCarriedObject();
    end
    if (false == PlayerShop.prepare(keeper, config)) then
        return false;
    end
    playerController:requestState("ShopState");
    return true;
end

function isShopOpen()
    return nil ~= playerController and true == playerController:isInState("ShopState");
end

-- For the shopkeeper script: true while its bubble says lines of the shop, then its reactOnSpeechDone hands the end to shopSpeechDone.
function isShopSpeech()
    return PlayerShop.ownsBubble();
end

function shopSpeechDone()
    PlayerShop.onSpeechDone();
end

-- Attention: the NPC scripts are modules of their own, see holdTalk.
_G.openShop = openShop;
_G.isShopSpeech = isShopSpeech;
_G.shopSpeechDone = shopSpeechDone;

ShopState["enter"] = function(gameObject)
    stopAttack();
    playerController:lockMovement("shop", true);
    holdPlayerInPlace();
    playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, 0, 0));
    animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
    -- Should the status bar navigation be on, the shop takes it over.
    if (true == isUiModeActive) then
        isUiModeActive = false;
        playerController:lockMovement("ui", false);
    end
    padFocusComponent:setActivated(true);
    PlayerShop.enter();
end

ShopState["execute"] = function(gameObject, dt)
    holdPlayerInPlace();
    PlayerShop.execute(dt);
    if (true == PlayerShop.wantsExit()) then
        playerController:requestState("WalkingStateJumpNRun");
    end
end

ShopState["exit"] = function(gameObject)
    PlayerShop.exit();

    -- On a scene change the state is left from the C++ disconnect, after the disconnect of this script, see TeleportState.
    if (nil == playerController) then
        do return end;
    end

    padFocusComponent:setActivated(false);
    playerController:lockMovement("shop", false);

    -- The last slot was confirmed with gamepad A (jump): the player must not jump, until it is released, see UiRelease.
    if (true == inputDeviceComponent:isActionDown(NOWA_A_JUMP)) then
        playerController:lockMovement("ui", true);
        UiRelease.waitForJumpRelease = true;
    end
end

---------------------------------------------------------------------------------------------------
-- The energy tank and the lucky star (bought in Emma's shop), see ENERGY_TANK and LUCKY_STAR in init.lua
---------------------------------------------------------------------------------------------------

-- seconds: the star still shines this long. shield: the golden capsule around him (LUCKY_STAR.shieldName in global.scene), shieldVisible
-- whether it is shown right now, shieldTime runs for its breathing.
LuckyStar = { seconds = 0, shield = nil, shieldVisible = false, shieldTime = 0 };

-- The item is used up: out of the inventory and out of what the next scene brings back (restoreInventory in init.lua).
local function consumeItem(resourceName)
    inventoryComponent:removeQuantity(resourceName, 1);
    rememberInventoryItem(resourceName, -1);
end

-- performAction "useEnergyTank": the energy is full again, the tank is gone. With full energy he keeps it.
function useEnergyTank()
    local maxEnergy = getMaxEnergy(getLevel());
    if (getEnergy() >= maxEnergy) then
        say(randomLine(ENERGY_TANK.fullLines));
        do return end;
    end
    consumeItem(ENERGY_TANK.resource);
    setEnergy(maxEnergy);
    playPlayerMagic(false);
    say(randomLine(ENERGY_TANK.usedLines));
    log("[PrehistoricLax] Energy tank used -> energy: " .. toString(getEnergy()));
end

function isLuckyStarActive()
    return LuckyStar.seconds > 0;
end

-- The blink interval of updateHitReaction: the lucky star blinks faster than the i-frames of a hit.
function getHitBlinkInterval()
    if (true == isLuckyStarActive()) then
        return LUCKY_STAR.blinkInterval;
    end
    return PLAYER_IFRAME_BLINK_INTERVAL;
end

-- The pitch of the level music of the GameState (getLevelMusic only exists in the game, not in the editor). Set every frame while the
-- star shines, so a piece the playlist starts meanwhile is fast too. Attention: no comparison of the returned sound objects, each call
-- may bring a new lua object for the same sound.
local function setLevelMusicPitch(pitch)
    if (nil == getLevelMusic) then
        do return end;
    end
    local music = getLevelMusic();
    if (nil ~= music and math.abs(music:getPitch() - pitch) > 0.001) then
        music:setPitch(pitch);
    end
end

-- The speed of the level music of this scene from LEVEL_MUSIC_SPEED in init.lua (1 = normal). Only if every piece of the scene's
-- LEVEL_MUSIC list has the same speed, Lua does not know which piece of a list plays.
function getLevelMusicBaseSpeed()
    if (nil == LEVEL_MUSIC or nil == LEVEL_MUSIC_SPEED) then
        return 1.0;
    end
    local entry = LEVEL_MUSIC[Core:getSceneName()];
    if (nil == entry) then
        return 1.0;
    end
    if ("string" == type(entry)) then
        entry = { entry };
    end
    local speed = nil;
    for i = 1, #entry do
        local pieceSpeed = LEVEL_MUSIC_SPEED[entry[i]] or 1.0;
        if (nil == speed) then
            speed = pieceSpeed;
        elseif (math.abs(speed - pieceSpeed) > 0.001) then
            return 1.0;
        end
    end
    return speed or 1.0;
end

-- The speed the level music plays at right now, without the lucky star: getLevelMusicBaseSpeed, but a slower music (boss) plays at
-- normal speed, while the player has LEVEL_MUSIC_LOW_ENERGY_FRACTION (init.lua) of his max energy left or less. Not while he is broken
-- (energy 0): the music goes back to its own speed until he respawns with full energy.
function getLevelMusicSpeed()
    local baseSpeed = getLevelMusicBaseSpeed();
    if (baseSpeed >= 1.0 or nil == LEVEL_MUSIC_LOW_ENERGY_FRACTION or nil == energy or nil == level) then
        return baseSpeed;
    end
    local currentEnergy = getEnergy();
    local maxEnergy = getMaxEnergy(getLevel());
    if (currentEnergy > 0 and maxEnergy > 0 and currentEnergy <= maxEnergy * LEVEL_MUSIC_LOW_ENERGY_FRACTION) then
        return 1.0;
    end
    return baseSpeed;
end

-- The shield is a global game object without physics, so its scene node may follow him every frame.
local function showLuckyStarShield(visible)
    if (nil == LuckyStar.shield or LuckyStar.shieldVisible == visible) then
        do return end;
    end
    LuckyStar.shieldVisible = visible;
    LuckyStar.shield:setVisible(visible);
end

local function updateLuckyStarShield(dt)
    if (nil == LuckyStar.shield or nil == prehistoricLax) then
        do return end;
    end
    LuckyStar.shieldTime = LuckyStar.shieldTime + dt;
    local node = LuckyStar.shield:getSceneNode();
    node:setPosition(prehistoricLax:getPosition() + LUCKY_STAR.shieldOffset);
    local scale = 1.0 + LUCKY_STAR.shieldPulse * math.sin(LuckyStar.shieldTime * LUCKY_STAR.shieldPulseSpeed);
    node:setScale(Vector3(scale, scale, scale));
    -- The star is about to go out: the shield flickers.
    local visible = true;
    if (LuckyStar.seconds <= LUCKY_STAR.shieldWarnTime) then
        visible = 0 == math.floor(LuckyStar.seconds / LUCKY_STAR.shieldWarnInterval) % 2;
    end
    showLuckyStarShield(visible);
end

-- Called in connect: the shield as it was in the scene before (HideOnConnect hid it). Optional, without it the star works as before.
function initLuckyStar()
    LuckyStar.shield = AppStateManager:getGameObjectController():getGameObjectFromName(LUCKY_STAR.shieldName);
    LuckyStar.shieldVisible = true;
    LuckyStar.shieldTime = 0;
    if (nil == LuckyStar.shield) then
        log("[PrehistoricLax] Lucky star: the shield '" .. LUCKY_STAR.shieldName .. "' is missing in global.scene.");
    end
    showLuckyStarShield(false);
end

-- performAction "useLuckyStar": nothing hurts him for LUCKY_STAR.seconds, he blinks (updateHitReaction), a golden shield surrounds him and
-- the music plays faster.
function useLuckyStar()
    if (true == isLuckyStarActive()) then
        say(randomLine(LUCKY_STAR.activeLines));
        do return end;
    end
    consumeItem(LUCKY_STAR.resource);
    LuckyStar.seconds = LUCKY_STAR.seconds;
    -- The i-frames of a hit do the rest: canPlayerBeHit and applyDamage skip, the player blinks.
    invulnerableTimer = LUCKY_STAR.seconds;
    blinkTimer = LUCKY_STAR.blinkInterval;
    setLevelMusicPitch(getLevelMusicSpeed() * LUCKY_STAR.musicPitch);
    LuckyStar.shieldTime = 0;
    updateLuckyStarShield(0);
    playPlayerMagic(true);
    say(randomLine(LUCKY_STAR.usedLines));
    log("[PrehistoricLax] Lucky star for " .. toString(LUCKY_STAR.seconds) .. " s");
end

-- Also called in disconnect: setLevelMusicPitch only touches the music, if its pitch differs.
function endLuckyStar()
    LuckyStar.seconds = 0;
    showLuckyStarShield(false);
    setLevelMusicPitch(getLevelMusicSpeed());
end

-- A scene that must hurt him (the stampede of Level42, TRexChase.lua) takes a running star away.
function cancelLuckyStar()
    if (false == isLuckyStarActive()) then
        do return end;
    end
    invulnerableTimer = 0;
    setPlayerVisible(true);
    endLuckyStar();
end
_G.cancelLuckyStar = cancelLuckyStar;

-- Called every frame in update. Without the star the music plays at its speed from LEVEL_MUSIC_SPEED (every frame, so a piece the
-- GameState starts after the scene load or as the next of a list gets it too).
-- getLevelMusicSpeed: also the low energy rule (boss music at normal speed with 10 % energy or less).
function updateLuckyStar(dt)
    if (LuckyStar.seconds <= 0) then
        setLevelMusicPitch(getLevelMusicSpeed());
        do return end;
    end
    LuckyStar.seconds = LuckyStar.seconds - dt;
    -- Over, or the i-frames were taken away (ragdoll, respawn, new level).
    if (LuckyStar.seconds <= 0 or invulnerableTimer <= 0) then
        endLuckyStar();
        do return end;
    end
    setLevelMusicPitch(getLevelMusicSpeed() * LUCKY_STAR.musicPitch);
    updateLuckyStarShield(dt);
end

-- Called in disconnect: the star does not go through a door, the music of the next scene plays normally.
function resetLuckyStar()
    endLuckyStar();
    LuckyStar.shield = nil;
end

---------------------------------------------------------------------------------------------------
-- The helmet with the lamp (bought in Emma's shop), see HELMET_LAMP in init.lua
--
-- The helmet (global.scene, HELMET_LAMP.wornName) hangs at the head bone (TagPointComponent HelmetLampOnHead of the player), like the diving
-- goggles. The spot light (HELMET_LAMP.lightName) is a game object of its own: it follows the head every frame and shines where he looks.
-- On or off survives a scene change (Session.helmetLampOn).
---------------------------------------------------------------------------------------------------

HelmetLamp = { worn = nil, light = nil, lightComponent = nil, beam = nil };

-- In the dark (Level39) the lamp lit almost nothing. The spot shone exactly sideways, so it only grazed the walls and the
-- background, which face the camera: only the top of the floor got light. Now:
--   1. a visible light cone (HelmetLampBeam in global.scene: ProceduralGeometry plane, additive unlit datablock HelmetLampBeam with a wedge
--      gradient texture, brightness = "diffuse" in HelmetLampBeam.material.json) from the lamp forwards,
--   2. the spot itself sits a bit towards the camera and turns into the scene, so it hits the camera facing surfaces from the front
--      exactly where the cone points.
-- Tune values (not in init.lua on purpose, they only matter here; in the table, not as a new local: the main chunk is near the local limit):
HelmetLamp.beamConfig =
{
    name = "HelmetLampBeam",
    -- Must be Size.x of the ProceduralGeometryComponent (plane length): the cone starts at the lamp.
    length = 7.0,
    -- The cone a little in front of the player (towards the camera), so it is not cut by his own body.
    towardsCamera = 0.3,
    -- The spot: this far towards the camera and turned this many degrees into the scene.
    lightTowardsCamera = 1.5,
    lightYawIntoScene = 35.0,
    -- When he turned, the cone was turned around the up axis: edge on to the camera half way, gone for a moment, back at
    -- 180 degrees. Now the cone and the spot swing in the picture plane, through "down", like a lamp on a turning head: degrees per second.
    turnSpeed = 720.0,
    -- Falling (vertical velocity below fallVelocity): the lamp looks further down (HELMET_LAMP.fallPitchDegrees), so he sees where he lands.
    -- The pitch follows with pitchSpeed degrees per second.
    fallVelocity = -2.0,
    pitchSpeed = 240.0
};

function isHelmetLampOn()
    return true == Session.helmetLampOn;
end

local function showHelmetLamp(on)
    if (nil ~= HelmetLamp.worn) then
        HelmetLamp.worn:setVisible(on);
    end
    if (nil ~= HelmetLamp.beam) then
        HelmetLamp.beam:setVisible(on);
    end
    if (nil ~= HelmetLamp.lightComponent) then
        if (true == on) then
            HelmetLamp.lightComponent:setPowerScale(HELMET_LAMP.power);
        else
            HelmetLamp.lightComponent:setPowerScale(0.0);
        end
        HelmetLamp.lightComponent:setActivated(on);
    end
end

-- Called in connect: the helmet as it was in the scene before (HideOnConnect hid it).
function initHelmetLamp()
    local controller = AppStateManager:getGameObjectController();
    HelmetLamp.worn = controller:getGameObjectFromName(HELMET_LAMP.wornName);
    HelmetLamp.light = controller:getGameObjectFromName(HELMET_LAMP.lightName);
    -- Optional: without it the lamp works as before, only without the visible cone.
    HelmetLamp.beam = controller:getGameObjectFromName(HelmetLamp.beamConfig.name);
    HelmetLamp.lightComponent = nil;
    if (nil ~= HelmetLamp.light) then
        HelmetLamp.lightComponent = HelmetLamp.light:getLightSpotComponent();
    end
    if (nil == HelmetLamp.worn or nil == HelmetLamp.lightComponent) then
        log("[PrehistoricLax] Helmet lamp: '" .. HELMET_LAMP.wornName .. "' or '" .. HELMET_LAMP.lightName .. "' with a LightSpotComponent missing in global.scene.");
    end
    -- Only with the helmet in the inventory (a save game from before the purchase, a test start).
    if (true == isHelmetLampOn() and getRememberedInventoryQuantity(HELMET_LAMP.resource) <= 0) then
        Session.helmetLampOn = false;
    end
    showHelmetLamp(isHelmetLampOn());
end

-- Called in disconnect: hidden and dark again, the helmet is a global game object with a fixed place (editor). Session.helmetLampOn stays.
function resetHelmetLamp()
    showHelmetLamp(false);
    HelmetLamp.worn = nil;
    HelmetLamp.light = nil;
    HelmetLamp.lightComponent = nil;
    HelmetLamp.beam = nil;
    HelmetLamp.angle = nil;
    HelmetLamp.pitch = nil;
end

-- performAction "toggleHelmetLamp"
function toggleHelmetLamp()
    Session.helmetLampOn = false == isHelmetLampOn();
    showHelmetLamp(Session.helmetLampOn);
    if (true == Session.helmetLampOn) then
        -- nil: the lamp snaps to where he looks.
        HelmetLamp.angle = nil;
        HelmetLamp.pitch = nil;
        updateHelmetLamp(nil);
        say(randomLine(HELMET_LAMP.onLines));
    else
        say(randomLine(HELMET_LAMP.offLines));
    end
    log("[PrehistoricLax] Helmet lamp on: " .. tostring(Session.helmetLampOn));
end

-- From setPlayerVisible: the helmet blinks with him.
function blinkHelmetLamp(visible)
    if (true == isHelmetLampOn() and nil ~= HelmetLamp.worn) then
        HelmetLamp.worn:setVisible(visible);
    end
    if (true == isHelmetLampOn() and nil ~= HelmetLamp.beam) then
        HelmetLamp.beam:setVisible(visible);
    end
end

-- Called every frame in update: the light at the head, shining where he looks and down by the pitch. dt nil = snap (switched on).
-- The angle of the lamp in the picture plane (degrees, 0 = right, -90 = down, -180 = left) swings smoothly through "down" when he turns, so the
-- cone never stands edge on to the camera. The light has no physics, so the scene node may be set every frame.
function updateHelmetLamp(dt)
    if (false == isHelmetLampOn() or nil == HelmetLamp.light or nil == prehistoricLax) then
        do return end;
    end
    local config = HelmetLamp.beamConfig;
    local facing = getFacingSign();

    -- Pitch: further down while falling.
    local targetPitch = HELMET_LAMP.pitchDegrees;
    if (nil ~= playerController and playerController:getPhysicsComponent():getVelocity().y < config.fallVelocity) then
        targetPitch = HELMET_LAMP.fallPitchDegrees;
    end
    if (nil == HelmetLamp.pitch or nil == dt) then
        HelmetLamp.pitch = targetPitch;
    else
        local pitchStep = config.pitchSpeed * dt;
        HelmetLamp.pitch = HelmetLamp.pitch + math.max(-pitchStep, math.min(pitchStep, targetPitch - HelmetLamp.pitch));
    end

    -- Right: -pitch, left: -180 + pitch. Both lie in [-180, 0], so the way between them always goes through -90 (down).
    local targetAngle = -HelmetLamp.pitch;
    if (facing < 0) then
        targetAngle = -180.0 + HelmetLamp.pitch;
    end
    if (nil == HelmetLamp.angle or nil == dt) then
        HelmetLamp.angle = targetAngle;
    else
        local turnStep = config.turnSpeed * dt;
        HelmetLamp.angle = HelmetLamp.angle + math.max(-turnStep, math.min(turnStep, targetAngle - HelmetLamp.angle));
    end

    local radians = math.rad(HelmetLamp.angle);
    local planeDirection = Vector3(math.cos(radians), math.sin(radians), 0);
    -- Where the light starts: on a circle of lightRadius around the lamp on his head (lampHeight above the feet, lampOffset), always on the
    -- side it shines to. Formerly only x moved with the direction (lightForward) at a fixed height, so shining down (falling,
    -- pitch 60, or in the middle of a turn) the light and the cone started in the middle of his head.
    local position = prehistoricLax:getPosition() + HELMET_LAMP.lampOffset + Vector3(0, HELMET_LAMP.lampHeight, 0) + planeDirection * HELMET_LAMP.lightRadius;

    -- The spot shines along its -Z: the direction in the picture plane, turned lightYawIntoScene degrees into the scene (-Z).
    local intoScene = math.rad(config.lightYawIntoScene);
    local lightDirection = planeDirection * math.cos(intoScene) + Vector3(0, 0, -math.sin(intoScene));
    local node = HelmetLamp.light:getSceneNode();
    node:setPosition(position + Vector3(0, 0, config.lightTowardsCamera));
    node:setOrientation(Vector3(0, 0, -1):getRotationTo(lightDirection, Vector3(0, 1, 0)));

    -- The cone: a plane (lies in XZ, normal +Y) stood up to face the camera (+90 around X), its length along local X, then turned around
    -- the view axis (Z) to the angle. Its middle half the length in front of the lamp, so the narrow end starts at the lamp.
    if (nil ~= HelmetLamp.beam) then
        local beamOrientation = Quaternion(Degree(HelmetLamp.angle), Vector3(0, 0, 1)) * Quaternion(Degree(90), Vector3(1, 0, 0));
        local beamNode = HelmetLamp.beam:getSceneNode();
        beamNode:setPosition(position + planeDirection * (config.length * 0.5) + Vector3(0, 0, config.towardsCamera));
        beamNode:setOrientation(beamOrientation);
    end
end

---------------------------------------------------------------------------------------------------
-- The bombs (bought in Emma's shop), see BOMB in init.lua
--
-- The logic lives in PlayerBomb.lua: 'Use' puts the one bomb of global.scene into the hand (PlayerCarry), the throw costs a bomb and lights
-- the fuse, the blast hurts the enemies and, half, the player.
---------------------------------------------------------------------------------------------------

-- Called in connect, after initCarry.
function initBomb()
    PlayerBomb.setup(
    {
        player = prehistoricLax,
        inventory = inventoryComponent,
        getFacingSign = function()
            return getFacingSign();
        end,
        isCarrying = function()
            return isCarrying();
        end,
        attachToHand = function(object)
            attachCarriedObject(object);
        end,
        putDown = function()
            putDownCarriedObject();
        end,
        hitPlayer = function(sourcePosition, profile)
            hitPlayer(sourcePosition, profile);
        end,
        isEnemyDead = function(enemyId)
            return true == deadEnemies[enemyId];
        end,
        say = function(text)
            say(text);
        end
    });
end

-- performAction "useBomb"
function useBomb()
    PlayerBomb.use();
end

-- Called every frame in update.
function updateBomb(dt)
    PlayerBomb.update(dt);
end

-- Called in disconnect, after resetCarry.
function resetBomb()
    PlayerBomb.reset();
end

---------------------------------------------------------------------------------------------------
-- The weapons (club, sword ...), see WEAPONS in init.lua
--
-- The logic lives in PlayerWeapons.lua: which weapon is in the hand, the deflecting of projectiles and the charged spin. The damage of a
-- blow is done by WeaponStick.lua for every weapon.
---------------------------------------------------------------------------------------------------

-- Called in connect.
function initWeapons()
    PlayerWeapons.setup(
    {
        player = prehistoricLax,
        playerController = playerController,
        inputDevice = inputDeviceComponent,
        getFacingSign = function()
            return getFacingSign();
        end,
        isAttackHitActive = function()
            return true == isAttacking and true == attackHitActive;
        end,
        isCarrying = function()
            return isCarrying();
        end,
        getEnergy = function()
            return getEnergy();
        end,
        setEnergy = function(value)
            setEnergy(value);
        end,
        say = function(text)
            say(text);
        end,
        isEnemyDead = function(enemyId)
            return true == deadEnemies[enemyId];
        end,
        projectileHits = ProjectileHits,
        requestSpin = function()
            playerController:requestState("SpinState");
        end,
        playSpinAnimation = function(speed)
            animationBlender:setOverlaySpeed(speed);
            animationBlender:setOverlayAnimationForBoneChain1(AnimationBlender.ANIM_ATTACK_1, ATTACK_OVERLAY_BONE, ATTACK_BLEND_IN, false);
        end
    });
end

-- 'Use' with the item of a weapon (CLICK2POINT_USE_ON_SELF, weapon = ...).
function equipWeapon(name)
    PlayerWeapons.equip(name, false);
end

-- Called every frame in update.
function updateWeapons(dt)
    PlayerWeapons.update(dt);
end

-- Called in disconnect.
function resetWeapons()
    PlayerWeapons.reset();
end

-- The charged spin of the sword (WEAPONS.list.Sword.spin): Lax turns on the spot, every enemy around him is hit. A state of its own, so the
-- walking state does not turn him back meanwhile, and nothing hits him (canPlayerBeHit only in the walking state). Back in the walking
-- state its facing hold turns him to his side again.
SpinState = { };

SpinState["enter"] = function(gameObject)
    stopAttack();
    playerController:lockMovement("spin", true);
    holdPlayerInPlace();
    PlayerWeapons.startSpin();
end

SpinState["execute"] = function(gameObject, dt)
    holdPlayerInPlace();
    if (true == PlayerWeapons.updateSpin(dt)) then
        playerController:requestState("WalkingStateJumpNRun");
    end
end

SpinState["exit"] = function(gameObject)
    PlayerWeapons.endSpin();

    -- On a scene change the state is left from the C++ disconnect, after the disconnect of this script, see TeleportState.
    if (nil == playerController) then
        do return end;
    end

    -- Attention: the omega is LATCHED by the physics, without the zero he would spin on.
    playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, 0, 0));
    playerController:lockMovement("spin", false);
    if (true == animationBlender:isOverlayAnimationActive()) then
        animationBlender:clearOverlayAnimation(ATTACK_BLEND_IN);
    end
end

---------------------------------------------------------------------------------------------------
-- Boss victory (BOSS_VICTORY in init.lua)
--
-- A boss script sends the BossDefeatedEvent when the fight is won (sendBossDefeated in init.lua), instead of opening the gates itself.
-- First the jingle: Lax can not move and cheers in the air with his arms up (the jump pose, like in the antigravity). Then the gates
-- go up and he says a line. A state of its own, so nothing hits him meanwhile (canPlayerBeHit only in the walking state).
-- If he can not cheer right now (broken, talking, knocked back ...), the gates open at once.
---------------------------------------------------------------------------------------------------
local BossVictory =
{
    listenerId = nil,
    timer = 0,
    doorsOpen = true,
    musicPaused = false,
    -- Jumps of joy done so far, time of the last one, the jump impulse of this frame must not be overwritten by holdPlayerInPlace
    hopsDone = 0,
    hopTimer = 0,
    hopThisFrame = false,
    landed = true,
    idleAgain = true
};

local function pauseLevelMusicForVictory()
    if (true ~= BOSS_VICTORY.pauseLevelMusic or nil == getLevelMusic) then
        do return end;
    end
    local music = getLevelMusic();
    if (nil ~= music and true == music:isPlaying()) then
        music:pause();
        BossVictory.musicPaused = true;
    end
end

local function resumeLevelMusicAfterVictory()
    if (false == BossVictory.musicPaused) then
        do return end;
    end
    BossVictory.musicPaused = false;
    if (nil == getLevelMusic) then
        do return end;
    end
    local music = getLevelMusic();
    if (nil ~= music and true == music:isPaused()) then
        music:play();
    end
end

local function playVictorySound(activated)
    if (nil == prehistoricLax) then
        do return end;
    end
    local sound = prehistoricLax:getSimpleSoundComponentFromName(BOSS_VICTORY.soundName);
    if (nil == sound) then
        log("[PrehistoricLax] Boss victory: no SimpleSound '" .. BOSS_VICTORY.soundName .. "' on the player (global.scene)");
        do return end;
    end
    -- Off first, so the jingle starts again from the beginning at the next boss (the component stays activated after a one-shot).
    sound:setActivated(false);
    if (true == activated) then
        sound:setActivated(true);
    end
end

-- The end of the victory: the gates go up, the music goes on. Only once per won fight.
local function finishBossVictory(sayLine)
    if (true == BossVictory.doorsOpen) then
        do return end;
    end
    BossVictory.doorsOpen = true;
    openBossAreaDoors();
    resumeLevelMusicAfterVictory();
    if (true == sayLine and nil ~= BOSS_VICTORY.lines and #BOSS_VICTORY.lines > 0) then
        say(randomLine(BOSS_VICTORY.lines));
    end
end

PrehistoricLax["onBossDefeated"] = function(eventData)
    log("[PrehistoricLax] Boss defeated: " .. toString(eventData["bossName"]));
    BossVictory.doorsOpen = false;
    BossVictory.timer = 0;

    if (nil ~= playerController and getEnergy() > 0 and true == playerController:isInState("WalkingStateJumpNRun")) then
        playerController:requestState("VictoryState");
        do return end;
    end

    -- He can not cheer now: at least the jingle, and the gates at once.
    pauseLevelMusicForVictory();
    playVictorySound(true);
    finishBossVictory(false);
end

-- Called in connect.
function connectBossVictory()
    BossVictory.timer = 0;
    BossVictory.doorsOpen = true;
    BossVictory.musicPaused = false;
    BossVictory.listenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.BossDefeatedEvent, PrehistoricLax["onBossDefeated"]);
end

-- Called in disconnect: a fight won right before a scene change still opens nothing anymore, the music of the next scene is not held.
function resetBossVictory()
    if (nil ~= BossVictory.listenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(BossVictory.listenerId);
        BossVictory.listenerId = nil;
    end
    BossVictory.doorsOpen = true;
    resumeLevelMusicAfterVictory();
end

VictoryState = { };

-- First he stands normally (idle) and turns to the camera, then 1-2 small jumps of joy (normal jump + landing), then he
-- stands and looks into the camera until the jingle is over. Values in BOSS_VICTORY (init.lua).
-- In the table, not as a new local: the main chunk is near the local limit.
BossVictory.startHop = function()
    BossVictory.hopsDone = BossVictory.hopsDone + 1;
    BossVictory.hopTimer = 0;
    BossVictory.hopThisFrame = true;
    BossVictory.landed = false;
    BossVictory.idleAgain = false;
    animationBlender:blend5(AnimationBlender.ANIM_JUMP_START, AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, false);
    playerController:getPhysicsComponent():applyRequiredForceForJumpVelocity(Vector3(0, BOSS_VICTORY.hopVelocity, 0));
end

VictoryState["enter"] = function(gameObject)
    stopAttack();
    playerController:lockMovement("victory", true);
    BossVictory.timer = 0;
    BossVictory.hopsDone = 0;
    BossVictory.hopTimer = 0;
    BossVictory.hopThisFrame = false;
    BossVictory.landed = true;
    BossVictory.idleAgain = true;

    pauseLevelMusicForVictory();
    playVictorySound(true);

    holdPlayerInPlace();
    animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
end

VictoryState["execute"] = function(gameObject, dt)
    -- The frame of a jump impulse: the latched velocity must not eat it (holdPlayerInPlace keeps only the vertical part).
    if (false == BossVictory.hopThisFrame) then
        holdPlayerInPlace();
    end
    BossVictory.hopThisFrame = false;

    -- Looks into the camera (the camera looks along -Z, so he faces +Z), a bit more each frame, like ReadState.
    playerController:getPhysicsComponent():applyOmegaForceRotateTo(Quaternion(Radian(0), Vector3(0, 1, 0)), Vector3(0, 1, 0), Reading.TURN_STRENGTH);

    if (false == animationBlender:isComplete()) then
        animationBlender:addTime(dt * playerController:getAnimationSpeed() / animationBlender:getLength(), "PlayerControllerJumpNRunComponent");
    end

    BossVictory.timer = BossVictory.timer + dt;
    BossVictory.hopTimer = BossVictory.hopTimer + dt;

    -- In the air: after the flight time the landing, then idle again.
    if (false == BossVictory.landed and BossVictory.hopTimer >= BOSS_VICTORY.hopAirTime) then
        BossVictory.landed = true;
        BossVictory.hopTimer = 0;
        animationBlender:blend5(AnimationBlender.ANIM_JUMP_END, AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, false);
    elseif (true == BossVictory.landed) then
        if (BossVictory.hopsDone < BOSS_VICTORY.hopCount) then
            -- The first jump after standing for a moment, the next one after the landing
            local waitTime = BOSS_VICTORY.hopPause;
            if (0 == BossVictory.hopsDone) then
                waitTime = BOSS_VICTORY.standTime;
            end
            if (BOSS_VICTORY.hopVelocity > 0 and BossVictory.hopTimer >= waitTime) then
                BossVictory.startHop();
            end
        elseif (false == BossVictory.idleAgain and true == animationBlender:isComplete()) then
            -- Landed for the last time: stands and looks into the camera
            BossVictory.idleAgain = true;
            animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
        end
    end

    if (BossVictory.timer >= BOSS_VICTORY.time) then
        playerController:requestState("WalkingStateJumpNRun");
    end
end

VictoryState["exit"] = function(gameObject)
    -- On a scene change the state is left from the C++ disconnect, after the disconnect of this script, see TeleportState.
    if (nil == playerController) then
        do return end;
    end
    playerController:lockMovement("victory", false);
    finishBossVictory(true);
end
