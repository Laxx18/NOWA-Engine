-- A better random seed. This was taken from http://lua-users.org/wiki/MathLibraryTutorial

math.randomseed(tonumber(tostring(os.time()):reverse():sub(1,6)))

function dump(o)
    if type(o) == 'table' then
        local s = '{ '        for k,v in pairs(o) do
            if type(k) ~= 'number' then k = '"'..k..'"' end
            s = s .. '['..k..'] = ' .. dump(v) .. ','
        end
        return s .. '} '
    else
        return tostring(o)
    end
end

-- Register your events here:
AppStateManager:getScriptEventManager():registerEvent("PlayerDeadEvent");
-- Sent by WeaponStick.lua for the killing hit (enemyId, enemyTagName, hitDirection).
AppStateManager:getScriptEventManager():registerEvent("EnemyDeadEvent");
AppStateManager:getScriptEventManager():registerEvent("PlayerAttackEvent");
-- Sent by WeaponStick.lua for every hit that does NOT kill the enemy (enemyId, hitDirection, remainingEnergy).
AppStateManager:getScriptEventManager():registerEvent("EnemyHitEvent");
-- Sent by an enemy's script every frame while the player is within its attack reach (enemyId).
AppStateManager:getScriptEventManager():registerEvent("EnemyNearPlayerEvent");
-- Sent by the boss area trigger when the player has entered the arena. The boss script starts its
-- fight on it, until then the boss only hovers and ignores the player.
AppStateManager:getScriptEventManager():registerEvent("BossFightStartEvent");
-- Sent by an enemy that makes itself defenceless on purpose (enemyId, isVulnerable). A boss does
-- that after every attack, so the player gets a window to strike: while it is set, the player's
-- script does not let that enemy start a contact attack, no matter how close the two bodies are.
AppStateManager:getScriptEventManager():registerEvent("EnemyVulnerableEvent");
-- Sent by a boss that hits by script instead of the contact attack (Mammoth.lua) at the moment its blow lands
-- (enemyId, sourcePosition, strengthFactor, knockbackHorizontal, knockbackUp, onlyGrounded). The player's script
-- deals the damage, see onBossStrike in PrehistoricLax.lua.
AppStateManager:getScriptEventManager():registerEvent("BossStrikeEvent");
-- Sent by a boss script, when the boss fight is won (the last cat, the last brachio head ...), instead of opening the gates itself
-- (bossName). The player's script plays the victory jingle and pose and opens the gates afterwards, see BOSS_VICTORY and VictoryState
-- in PrehistoricLax.lua.
AppStateManager:getScriptEventManager():registerEvent("BossDefeatedEvent");
-- Sent by the player's script when the attack of an enemy is over (enemyId, isCounter): the last blow and its recovery are done. Not sent
-- when a hit broke the attack off before its blow. The gorilla runs off on it (hit and run, Gorilla.lua).
AppStateManager:getScriptEventManager():registerEvent("EnemyAttackEndedEvent");
-- Sent by the player's script when a thrown object (a crate, see CARRY) hits an enemy (enemyId, hitDirection, damageFactor,
-- knockbackFactor, hitPosition). WeaponStick.lua deals the damage, so the energy of the enemies is kept in one place.
AppStateManager:getScriptEventManager():registerEvent("ThrownObjectHitEvent");


CameraFx =
{
    -- ── Player hit ───────────────────────────────────────────────────────────────────
    -- impact(strength) scales shake, punch zoom and hitstop off one 0..1 number. The base is what
    -- even the lightest nip is worth, the scale is what the share of the energy bar adds on top.
    -- Base plus scale stays below 1 on purpose: a single ordinary hit should not spend the whole
    -- range, otherwise there is nothing left for a boss to feel stronger with.
    playerHitBase = 0.18,
    playerHitScale = 0.5,
 
    -- ── Landing ──────────────────────────────────────────────────────────────────────
    -- Shake at a full strength landing. The script scales this with the fall time, counted from
    -- the same 0.5 second threshold the dust particle uses.
    landShake = 0.3,
    -- Fall time ABOVE the 0.5 second threshold at which the landing shake reaches full strength.
    landFullFallTime = 1.0,
 
    -- ── Enemy kill ───────────────────────────────────────────────────────────────────
    -- Deliberately below a player hit. A kill is the player's own doing, so it wants confirmation,
    -- not punishment - shake that reads as damage on a win teaches the wrong thing.
    enemyKillImpact = 0.3,
 
    -- ── Level up ─────────────────────────────────────────────────────────────────────
    -- POSITIVE punch, so the camera breathes outwards and comes back. Slower than a hit punch,
    -- because this one is meant to be noticed rather than felt.
    levelUpPunch = 0.12,
    levelUpPunchTime = 0.45,
 
    -- ── Danger contact, spikes and lava ──────────────────────────────────────────────
    -- Small, and only every dangerShakeInterval seconds. The contact handler runs every frame, and
    -- shaking every frame pins the trauma at full strength: the decay never gets a turn and the
    -- result is a flat rumble that carries no information at all.
    dangerShake = 0.12,
    dangerShakeInterval = 0.35,
 
    -- ── Death ────────────────────────────────────────────────────────────────────────
    -- The hardest jolt in the game, plus a slow push in on the body. The zoom is what separates a
    -- death from an ordinary hit: the hit is a jolt and over, the death keeps closing in.
    deathShake = 0.8,
    deathHitstop = 0.14,
    deathZoom = 0.75,
    deathZoomTime = 1.2,
 
    -- ── Portal ───────────────────────────────────────────────────────────────────────
    -- Pulls back while the portal path plays. The player has no control during it, so a wider
    -- framing costs him nothing and shows where he is being taken.
    portalZoom = 1.25,
    portalZoomTime = 0.5,

    -- ── Detail camera ────────────────────────────────────────────────────────────────
    -- A short press of the camera key (R3 / V) glides the camera closer to Lax (detailZoom of the scene's framing, in detailZoomTime
    -- seconds), the next short press back. Off at every boss fight start. Holding the key for cameraModeHoldTime switches 3D / 2D.
    detailZoom = 0.55,
    detailZoomTime = 0.4,
    cameraModeHoldTime = 0.5
};

-- Levers and other mechanics
LEVER_ANIMATION = "ANIM_PICKUP_1";
LEVER_PULL_TIME = 1.2;

-- 'Take': an item lying at the feet of the player is picked up by bending down. One that is higher than this above the feet
-- (e.g. the shoes on the pedestal in Level5) is grabbed in front of him with PICKUP_HIGH_ANIMATION instead, see PickupState.
PICKUP_HIGH_ITEM_HEIGHT = 0.8;
PICKUP_HIGH_ANIMATION = "ANIM_ATTACK_1";

---------------------------------------------------------------------------------------------------
-- Pterodactyl, the first end boss. Everything the fight is tuned with lives here, Pterodactyl.lua
-- only reads it.
--
-- The fight is one readable loop: patrol -> attack -> hold still -> patrol. The holding still is
-- the whole point. The boss flies out of reach most of the time, so the ONLY moment the player can
-- land a hit is the window after an attack, and the player has to jump for it.
---------------------------------------------------------------------------------------------------
PTERODACTYL =
{
    -- ── Arena ────────────────────────────────────────────────────────────────────────
    -- The box the boss may fly in. Every flight target is clamped into it, so the boss can never
    -- end up inside the level geometry or outside of the camera. z is the 2.5D depth plane.
    minX = 16,
    maxX = 38,
    minY = 2,
    maxY = 6,
    z = -7.0,

    -- ── Speeds ───────────────────────────────────────────────────────────────────────
    -- Attention: both must stay below the MaxSpeed of the physics component, the moving behavior
    -- clamps the steering velocity against it.
    cruiseSpeed = 7.0,
    diveSpeed = 12.0,

    -- ── Start of the fight ───────────────────────────────────────────────────────────
    -- One roar before the first attack, so the player knows what just started.
    roarTime = 1.3,

    -- ── Patrol ───────────────────────────────────────────────────────────────────────
    -- A sweep across the whole arena, always starting away from the player, so the boss crosses the
    -- screen once before it attacks. patrolAmplitude lifts the middle waypoint, which turns the
    -- straight line into an arc.
    patrolY = 12.0,
    patrolAmplitude = 3.0,

    -- ── Dive attack ──────────────────────────────────────────────────────────────────
    -- Climbs over the player first and comes down from there, so the swoop reads as a swoop. The
    -- damage itself is the ordinary contact attack every enemy has, see the profile below.
    diveApproachHeight = 5.0,
    diveHeightOverPlayer = 0.8,
    diveArcRadius = 7.0,   -- horizontal distance from the player at which the dive starts
    diveArcPoints = 12,    -- waypoints of the arc, more = rounder

    -- ── Egg attack ───────────────────────────────────────────────────────────────────
    -- Sweeps back and forth above the player and drops eggs for eggDropTime seconds, one every
    -- eggIntervalMS. So the number of eggs is eggDropTime / interval: about 16 on Normal, 24 on Hard.
    -- HARD throws MORE eggs in the same time instead of throwing longer: a longer egg phase would
    -- only make the player wait longer for the window, a denser one is what makes it harder.
    -- The interval set here overrides the SpawnInterval of the SpawnComponent in the scene.
    eggHeight = 12,
    eggDropTime = 10,
    eggIntervalMS = { Normal = 500, Hard = 350 },
    -- Milliseconds an egg lives, then the SpawnComponent deletes it. The fall from eggHeight takes about one second, so an
    -- egg lies on the ground only briefly. Formerly the 8 seconds of the scene (SpawnLifeTime): the eggs stayed much too
    -- long and were hard to see behind the decor, but still took energy on contact.
    eggLifeTimeMS = 1800,
    -- Egg attack: half width of the sweep around the player, and its speed. Twice the half
    -- width must fit into the arena (maxX - minX).
    eggSweepHalfWidth = 9.0,
    eggSweepSpeed = 6.0,

    -- ── The window the player is supposed to use ─────────────────────────────────────
    -- After EVERY attack the boss drops to jump height next to the player and holds still. Beside
    -- him and not on top of him, otherwise the two bodies push each other around.
    vulnerableHeightOverPlayer = 3.0,
    vulnerableOffsetX = 1.2,
    vulnerableTime = 2.5,

    -- ── Reaction to a landed hit ─────────────────────────────────────────────────────
    -- Thrown back and stunned briefly, then it carries on with whatever it was doing. The stun time
    -- is NOT subtracted from the window above: the window is paused while the boss is thrown back,
    -- so a hit is always rewarded with a chance at the next one.
    hitKnockbackHorizontal = 9.0,
    hitKnockbackUp = 3.5,
    hitStunTime = 0.7,

    -- ── Facing ───────────────────────────────────────────────────────────────────────
    -- facingRunUp: before the boss arrives somewhere (dive start, window) it first flies a short
    -- horizontal leg towards the player, so the auto orientation has time to turn it his way.
    -- rotationSpeed is the turn rate of the MovingBehavior, see setRotationSpeed.
    facingRunUp = 4.0,
    rotationSpeed = 10.0,

    -- ── Effects ──────────────────────────────────────────────────────────────────────
    -- Below this height above the arena floor the wings whirl up dust (game object PteroDowndraft in Level5, see Pterodactyl.lua).
    downdraftHeight = 4.5,

    goalRadius = 1.0
};

---------------------------------------------------------------------------------------------------
-- Mammoth, the second end boss (Level11). Everything the fight is tuned with lives here, Mammoth.lua
-- only reads it.
--
-- The rule of the fight: from the front it can not be hurt. Its tusks and its skull block the cudgel
-- (frontArmor in its profile, see WeaponStick.lua). The player gets behind it - jump over its head
-- and slide down its back - and clubs its rump, or lures it into ramming the wall and hits it while
-- it stands there dizzy.
--
-- Times are seconds, speeds m/s, strengths factors of 'strength' in EnemyProfiles.Mammoth.
-- Values in a { Normal = .., Hard = .. } table depend on the difficulty.
---------------------------------------------------------------------------------------------------
MAMMOTH =
{
    -- ── Arena ────────────────────────────────────────────────────────────────────────
    -- The inner side of the two gates. The charge ends crashDistance in front of these x values, the
    -- rocks fall between them.
    minX = 42.2,
    maxX = 80.2,

    -- ── Movement ─────────────────────────────────────────────────────────────────────
    -- Attention: both speeds must stay below the MaxSpeed of the physics component (20).
    walkSpeed = 2.5,
    chargeSpeed = 12.0,
    -- Strength of applyOmegaForceRotateTo. Low = a slow, heavy turn: the window to hit its back.
    turnStrength = 3.0,
    windupTurnStrength = 8.0,
    -- A turn that takes longer counts as done (something blocks the body).
    maxTurnTime = 2.5,

    -- ── Rhythm ───────────────────────────────────────────────────────────────────────
    -- Walking towards the player before the next big attack (charge and stomp alternate).
    stalkTime = 3.5,
    roarTime = 2.0,
    -- Trumpets and lowers the head before the charge: the warning to get ready for the jump.
    windupTime = 1.2,
    -- Standing after the charge has thrown the player away.
    brakeTime = 1.0,
    -- After the crash: staggers back (Damage_Heavy) for staggerTime, then shakes its dizzy head until stunTime.
    -- The whole stunTime it can be hit from the front too.
    staggerTime = 1.0,
    stunTime = { Normal = 3.5, Hard = 2.6 },
    -- Looks over its shoulder before it turns to a player behind it.
    lookTime = 1.4,
    -- The short twitch of a landed hit (Damage_Light). The state waits meanwhile.
    flinchTime = 0.35,

    -- ── Tusk swipe ───────────────────────────────────────────────────────────────────
    -- In front of it, close. Reach is measured from its head (half its length in front of its middle).
    tuskReach = 1.6,
    tuskImpactTime = 0.45,
    tuskTime = 1.2,
    tuskStrength = 1.0,
    tuskKnockbackHorizontal = 9.0,
    tuskKnockbackUp = 5.0,

    -- ── Stomp ────────────────────────────────────────────────────────────────────────
    -- Rears up and slams the ground. The shock wave only hits a player standing on the ground
    -- within stompRadius: jumping at the right moment is the dodge.
    stompImpactTime = 0.9,
    stompTime = 1.8,
    stompRadius = 7.0,
    stompStrength = 0.8,
    stompKnockbackHorizontal = 6.0,
    stompKnockbackUp = 7.0,
    -- Every stomp shakes rocks off the ceiling: this long in the rage, stompRockTimeCalm before (one or two rocks).
    stompRockTime = 1.5,
    stompRockTimeCalm = 0.9,
    -- The earth hump of the stomp (GroundWave.lua, game objects MammothWaveLeft / MammothWaveRight in the scene; without them the
    -- old shock wave within stompRadius). It runs waveSpeed m/s to both sides up to waveReach and hits the player when it arrives.
    -- waveHeight / waveWidth / waveDepth: size of the hump (height above the floor, half length along it, half depth into the screen).
    -- waveGroundOffset moves it up / down if the feet of the mammoth are not exactly on the floor.
    waveSpeed = 8.0,
    waveReach = 16.0,
    waveHeight = 0.9,
    waveWidth = 1.0,
    waveDepth = 2.5,
    waveGroundOffset = 0.0,
    stompShake = 0.6,

    -- ── Charge ───────────────────────────────────────────────────────────────────────
    -- Runs over the player if he does not jump: the hardest blow of the fight.
    chargeStrength = 1.3,
    chargeKnockbackHorizontal = 14.0,
    chargeKnockbackUp = 8.0,
    -- Distance of its head to the gate at which it counts as rammed.
    crashDistance = 0.6,
    crashShake = 0.8,

    -- ── Buck ─────────────────────────────────────────────────────────────────────────
    -- It does not take blows on its back forever: after backHitsBeforeBuck of them (or onBackTime
    -- seconds of the player standing on it) it bucks and throws him off.
    -- First it looks over its shoulder for buckWarnTime (the warning, time to get away), then it hops: impact buckImpactTime later,
    -- the buck ends buckTime after the warning.
    buckWarnTime = 0.6,
    buckImpactTime = 0.4,
    buckTime = 1.3,
    buckShake = 0.4,
    buckReach = 1.5,
    buckStrength = 0.6,
    buckKnockbackHorizontal = 8.0,
    buckKnockbackUp = 9.0,
    backHitsBeforeBuck = 3,
    onBackTime = 1.2,

    -- ── Rage (phase 2) ───────────────────────────────────────────────────────────────
    -- At rageEnergyFactor of its energy it trumpets again: everything gets rageSpeedFactor faster and
    -- rocks fall from the ceiling while it roars, stomps and stands dizzy.
    rageEnergyFactor = 0.5,
    rageSpeedFactor = 1.25,
    roarShake = 0.5,
    -- The SpawnComponent of RockSpawner in the scene: one rock every rockIntervalMS, gone after rockLifeTimeMS.
    rockIntervalMS = { Normal = 450, Hard = 300 },
    rockLifeTimeMS = 2500,
    rockScatterRadius = 5.5,
    rockSpawnHeight = 8.0,

    -- ── Misc ─────────────────────────────────────────────────────────────────────────
    -- A boss bar, wider than the one of the normal enemies.
    energyBarWidth = 3.0,
    -- Only if the size of the game object can not be read: half its length and its height.
    fallbackHalfLength = 2.5,
    fallbackHeight = 3.5
};

-- The mammoth of Level26 (TagName "MammothWild", EnemyProfiles.MammothWild): no boss, a normal enemy the player may beat for the
-- experience, or just walk around. Same Mammoth.lua, everything not listed here comes from MAMMOTH. No boss area trigger: it wakes up as
-- soon as the player is inside its arena (between minX and maxX, at most wakeRangeY above or below it).
-- The arena of Level26 is the room between the two low pillars (x 48 and 66) under the ceiling at y 12, RockSpawner at y 11.4.
MAMMOTH_WILD = setmetatable(
{
    minX = 49.2,
    maxX = 65.8,
    wakeOnApproach = true,
    wakeRangeY = 4.0
}, { __index = MAMMOTH });

-- Which mammoth uses which values (by TagName), see connect in Mammoth.lua. Not listed: MAMMOTH (the boss of Level11).
MAMMOTH_BY_TAG = { MammothWild = MAMMOTH_WILD };

---------------------------------------------------------------------------------------------------
-- The sabertooth cats of Level28 (third end boss, Sabertooth.lua). Two cats, TagName "Sabertooth" and "Sabertooth2" (both isBoss, see
-- EnemyProfiles): they hunt as a pack, come from both sides, jump and never get tired. Their blows come from the script
-- (BossStrikeEvent), the factors scale the strength of the profile.
SABERTOOTH =
{
    -- ── Arena ────────────────────────────────────────────────────────────────────────
    -- The inner side of the two gates of Level28 (walls at x 51 and 101).
    minX = 52.2,
    maxX = 100.8,

    -- ── Movement ─────────────────────────────────────────────────────────────────────
    -- Attention: below the MaxSpeed of the physics component (20). The player runs 8.
    -- 2026-11-23 faster (Lax: "lahm"): it closes in on the player instead of strolling.
    stalkSpeed = 6.0,
    runSpeed = 11.0,
    -- On a slope it may rise at most |velocity x| * slopeClimbFactor (the hill of Level28, about 50 degrees), see drive in Sabertooth.lua.
    slopeClimbFactor = 1.2,
    -- Falling faster than this counts as 'not on the ground' (downhill it falls a bit all the time), see isGrounded.
    groundedFallSpeed = 8.0,
    -- Fast turns: a cat, not a mammoth.
    turnStrength = 14.0,
    -- 2026-11-24 slope (Lax: "sehr steif, bleiben bei Steigung immer gerade"): on the ground the cat leans with the hill. Two rays down at
    -- +-halfLength * slopeRayFactor (in x), started slopeRayUp above its feet. A ray longer than slopeRayUp + slopeGroundGap finds no ground
    -- under that paw: then it is in the air and leans with its flight arc instead (airPitchFactor, 0 = level). Never more than maxSlopeTilt /
    -- maxAirPitch degrees, tiltFollow is how fast it follows (per second). See updateTilt in Sabertooth.lua.
    slopeRayFactor = 0.6,
    slopeRayUp = 1.5,
    slopeGroundGap = 0.8,
    slopeRayCategories = "All-Danger-Cart-Player-Enemy-Weapon-Item",
    maxSlopeTilt = 50,
    maxAirPitch = 25,
    airPitchFactor = 0.5,
    tiltFollow = 8.0,
    -- Its body hurts only from the middle forward (pounce, flank, lunge): a player at its tail or rump takes nothing. How far behind its middle
    -- (in metres) the touch still counts.
    behindTouchReach = 0.3,
    -- Its place: this far from the player on its side. Closer than arriveDistance it stands, further than runDistance it runs.
    standoffDistance = 3.5,
    arriveDistance = 0.5,
    runDistance = 3.0,
    -- Both cats on the same side: the one further away keeps this much further back (and leaps over the player when it may attack).
    outerExtraDistance = 2.5,
    -- Attacks start when the player is at most this far away (x).
    attackDistance = 8.0,

    -- ── Rhythm ───────────────────────────────────────────────────────────────────────
    roarTime = 1.4,
    rageRoarTime = 1.2,
    -- Only one cat attacks at a time: after an attack start the partner waits this long (so they come alternately from left and right).
    attackGap = { Normal = 0.8, Hard = 0.5 },
    -- The own pause of a cat after its pounce or lunge.
    attackCooldown = 0.9,
    -- The short twitch of a landed hit.
    flinchTime = 0.2,
    -- After this many blows in a row it jumps back (Backoff). Forgotten after hitMemoryTime seconds of stalking.
    hitsBeforeBackoff = 3,
    hitMemoryTime = 2.0,
    backoffHorizontal = 7.0,
    backoffUp = 7.0,
    backoffRecoverTime = 0.3,

    -- ── Pounce ───────────────────────────────────────────────────────────────────────
    -- Crouch (the warning), then a leap in an arc to where the player will be: his x speed times the flight time times pounceLead.
    -- Hard keeps the warning times (nobody reacts faster), formerly Hard 0.35.
    crouchTime = { Normal = 0.45, Hard = 0.45 },
    pounceUpVelocity = 11.0,
    pounceMaxSpeed = 14.0,
    pounceLead = 0.8,
    -- Touch reach in the air (beyond half its length).
    pounceHitReach = 0.4,
    pounceStrength = 1.0,
    pounceKnockbackHorizontal = 10.0,
    pounceKnockbackUp = 6.0,
    -- After the landing: the moment to hit it.
    pounceRecoverTime = { Normal = 0.6, Hard = 0.45 },
    landShake = 0.2,

    -- ── Lunge ────────────────────────────────────────────────────────────────────────
    -- Telegraph (the warning), then a flat dash through the player. Only hits below lungeHitHeightFactor * its height: jump over it.
    -- Hard keeps the warning times, formerly Hard 0.3.
    telegraphTime = { Normal = 0.4, Hard = 0.4 },
    lungeSpeed = 16.0,
    lungeDistance = 10.0,
    lungeOvershoot = 2.5,
    lungeHitReach = 0.2,
    lungeHitHeightFactor = 0.8,
    lungeStrength = 0.9,
    lungeKnockbackHorizontal = 12.0,
    lungeKnockbackUp = 5.0,
    skidTime = { Normal = 0.5, Hard = 0.35 },

    -- ── Flank ────────────────────────────────────────────────────────────────────────
    -- The leap over the player to the other side: higher than the pounce, lands flankDistance behind him.
    flankUpVelocity = 13.5,
    flankDistance = 3.5,
    flankMaxSpeed = 16.0,
    flankMaxDistance = 12.0,
    -- Outer this long before it leaps, then not again for flankCooldown seconds.
    flankDelay = 0.6,
    flankCooldown = 2.5,
    flankRecoverTime = 0.35,

    -- ── Close attacks ────────────────────────────────────────────────────────────────
    -- The player right in front of it: the right paw (Sabertooth_Attack_1) and the bite (Sabertooth_Attack_2) in turn, every
    -- frenzyEvery-th time the frenzy (Sabertooth_Attack_3). Reach from its head, height above its feet. Times in seconds of the clip
    -- (impactTime = the moment the blow lands, time = when the attack is over).
    swipeHeight = 1.6,
    swipeCooldown = 0.6,
    paw = { reach = 1.2, impactTime = 0.45, time = 0.9, strength = 0.7, knockbackHorizontal = 8.0, knockbackUp = 4.5 },
    bite = { reach = 0.9, impactTime = 0.5, time = 1.0, strength = 0.9, knockbackHorizontal = 6.0, knockbackUp = 3.5 },
    -- Rears up on its hind legs and strikes left and right in turn: one blow at every time of hitTimes (higher, it reaches a jumping player).
    frenzyEvery = 3,
    frenzy = { reach = 1.5, height = 2.6, hitTimes = { 0.6, 1.0, 1.4 }, time = 2.0, strength = 0.5, knockbackHorizontal = 7.0, knockbackUp = 5.0 },

    -- ── Player on its back ───────────────────────────────────────────────────────────
    onBackTime = 0.5,
    shakeOffUp = 7.0,
    shakeOffStrength = 0.5,
    shakeOffKnockbackHorizontal = 7.0,
    shakeOffKnockbackUp = 9.0,

    -- ── Rage ─────────────────────────────────────────────────────────────────────────
    -- The partner is dead: the survivor roars, everything rageSpeedFactor faster, every pause times ragePauseFactor.
    rageSpeedFactor = 1.25,
    ragePauseFactor = 0.65,
    roarShake = 0.4,
    deathShake = 0.5,
    deathSpin = 8.0,

    -- ── Misc ─────────────────────────────────────────────────────────────────────────
    -- A landing counts when the body falls slower than the arc by this much (the ground holds it), latest after maxAirTime.
    landVelocityDelta = 2.5,
    maxAirTime = 2.5,
    -- The player's body height above his feet (for the touch in the air).
    playerHeight = 1.7,
    energyBarWidth = 2.0,
    -- Only if the size of the game object can not be read.
    fallbackHalfLength = 1.2,
    fallbackHeight = 1.3,

    -- The clips are registered in Sabertooth.lua (registerAnimations), like in Pterodactyl.lua.
    -- Playback speed per id (missing = 1).
    clipSpeeds =
    {
        ANIM_WALK_NORTH = 1.3,
        ANIM_RUN = 2.3,
        ANIM_IDLE_2 = 0.4,
        ANIM_IDLE_3 = 1.5
    }
};

-- The third sabertooth of Level28 (SabertoothWatcher.lua): it only watches from the ledge behind the hill and walks to where Lax is.
SABERTOOTH_WATCHER =
{
    -- The ledge WatcherLedge_0 (x 53 .. 100), its ends minus half a cat.
    minX = 54.5,
    maxX = 98.5,
    -- Walks after Lax once he is further away than startDistance (x), stops within arriveDistance.
    startDistance = 3.0,
    arriveDistance = 0.8,
    -- Further away than runDistance it runs.
    runDistance = 7.0,
    walkSpeed = 4.0,
    runSpeed = 10.0,
    walkClipSpeed = 1.1,
    runClipSpeed = 2.2,
    turnStrength = 10.0,
    -- Now and then it looks around (Sabertooth_Look_Side / Sabertooth_Look_Back) for lookTime seconds.
    lookIntervalMin = 5.0,
    lookIntervalMax = 10.0,
    lookTime = 3.0
};

-- What the cats of Level28 share (Sabertooth.lua): which ones live and where they are, and the pause until the next attack of the pack.
SABERTOOTH_PACK = { members = {}, attackLock = 0, fightSize = 0 };

-- The brachiosaurus of Level30 (Brachiosaurus.lua, TagName Brachiosaurus). It stands down in the water of the canyon, its head sticks out.
-- Slow and sluggish on purpose: watch it, keep away while it attacks, then jump up and hit its HEAD (headOnlyHeight in
-- EnemyProfiles.Brachiosaurus). Distances in metres, measured from its middle (its position, at its feet); 'front' > 0 is in front of it.
BRACHIOSAURUS =
{
    -- Its stretch of the basin: its start x (editor position) +- rangeHalfWidth. It never walks out of it.
    rangeHalfWidth = 8.0,
    -- Wakes up (roars once) when the player is this close (x / y), falls back to idling when he is further away than sleepDistance.
    wakeDistanceX = 12.0,
    wakeDistanceY = 9.0,
    sleepDistanceX = 18.0,
    sleepDistanceY = 12.0,
    -- Idle clips switch every idleSwitchTime seconds while it waits.
    idleSwitchTime = 4.0,
    roarTime = 2.6,
    -- Walking: slow. It stops followDistance in front of the player.
    walkSpeed = 1.5,
    followDistance = 3.0,
    -- Turning around: slow (omega strength), and the turn clip plays for turnTime seconds. It turns when the player is more than
    -- turnBehindDistance behind its middle.
    turnStrength = 2.5,
    turnTime = 1.6,
    turnBehindDistance = 1.0,
    -- Attacks: when the player is at most attackDistance in front of it and at most attackMaxDy above its feet. Its body is 5.1 m long,
    -- so the head ends about 2.5 m in front of its middle: the zones below reach only about 1 m past it.
    attackDistance = 4.0,
    attackMaxDy = 3.5,
    telegraphTime = 0.8,
    -- After every attack it stands with lowered head for recoverTime: the window for the blow on the head. Then at least
    -- attackCooldown until the next one.
    -- Formerly 2.2, longer for more tolerance.
    recoverTime = 3.0,
    -- 2.5 -> 1.5, it was too passive.
    attackCooldown = 1.5,
    -- A blow outside the recover window is answered at once: in the air with the head toss, on the
    -- ground with a warning of only counterTelegraphTime and its next attack. A player who jumps at its head while it follows gets the head
    -- toss too, at most every airTossCooldown seconds.
    counterTelegraphTime = 0.35,
    airTossCooldown = 1.5,
    -- The short twitch of a landed hit.
    flinchTime = 0.6,
    -- Anti-air (enemy balance 2026-12-07): after antiAirAfter blows on its head in ONE recover it tosses its head up (headToss) and the
    -- recover is over. The toss only hits a player in the air (the third jump in a row), standing and waiting is safe. Clip: Roar.
    antiAirAfter = 2,
    headToss = { time = 1.3, hitTime = 0.35, frontMin = 0.5, frontMax = 4.5, minDy = 0.3, maxDy = 7.0, strength = 0.8, knockbackHorizontal = 7.0, knockbackUp = 9.0 },
    -- The order of the attacks (index into 'attacks'), again and again.
    attackOrder = { 1, 2, 1, 3 },
    -- Per attack: the clip (1 = Attack_1, 2 = Attack_2, 3 = Attack_3), how long it lasts (time), when the blow lands (hitTime, seconds
    -- after the start), the zone of the player's feet (frontMin..frontMax in front of its middle, minDy..maxDy above its feet), the damage
    -- (strength = factor on EnemyProfiles.Brachiosaurus.strength) and the knockback. hitTime is a guess from the clip lengths: tune it
    -- to the moment the foot / tail really comes down.
    attacks =
    {
        -- Rears up and stomps down with the front legs.
        { clip = 1, time = 2.0, hitTime = 0.9, frontMin = 0.0, frontMax = 3.8, minDy = -1.0, maxDy = 3.5, strength = 1.0, knockbackHorizontal = 9.0, knockbackUp = 6.0 },
        -- Turns around and sweeps the tail from below: only low (maxDy), jumping saves the player.
        { clip = 2, time = 1.67, hitTime = 0.5, frontMin = -1.0, frontMax = 4.0, minDy = -1.0, maxDy = 1.0, strength = 0.8, knockbackHorizontal = 10.0, knockbackUp = 7.0 },
        -- Turns around and kicks with the hind legs.
        { clip = 3, time = 2.0, hitTime = 0.7, frontMin = -1.0, frontMax = 3.5, minDy = -1.0, maxDy = 3.0, strength = 1.1, knockbackHorizontal = 12.0, knockbackUp = 5.0 }
    },
    -- Playback speed per clip name (missing = 1). It is a giant: walking a bit slower looks heavier.
    clipSpeeds = { Walk = 0.8 },
    -- The stomp of Attack_1 shakes the ground: a player on the ground within stompDazeReachX (x from its middle) and stompDazeMaxDy (height
    -- from its feet) is dazed for stompDazeTime seconds (dazePlayer in PrehistoricLax.lua), also outside the zone of the blow. A jump saves him.
    stompDazeReachX = 7.0,
    stompDazeMaxDy = 1.5,
    stompDazeTime = 0.7
};

-- The boss of the canyon, Level35 (BrachioBoss.lua, TagNames BrachioBoss, BrachioBoss2, BrachioBoss3): brachiosaurs in pits under the floor
-- of the arena. Only the neck and the head come out, spit fireballs at the player and go down again, then they come up in another pit
-- chosen by chance (whack-a-mole). A blow on the head and the head goes down at once. Heights in metres from the top of the floor
-- (y of the Node game object "BrachioPit_<n>" on top of each pit), the body origin is at its feet.
BRACHIO_BOSS =
{
    -- The Node game objects on top of the pits and the fireball game objects (parked below the level), numbered from 0.
    pitPrefix = "BrachioPit_",
    firePrefix = "BrachioFire_",
    -- Hidden: its feet this far below the top of the floor (the bottom of the pit, the head top is then just below the floor).
    downDepth = 4.0,
    -- Up LOW: its feet this far below the top of the floor. Neck and head are out, the body (2.2 m high) stays below the floor. The head
    -- (about 1.2 m above the floor) is hit from the floor, not from a ledge.
    upDepth = 2.25,
    -- Up HIGH: the whole body is out (feet on the level of the floor). The head (about 3.45 m above the floor) is only reachable with a
    -- jump or from a ledge (headOnlyHeight of the profile counts from its feet). Its attack is the fire wave along the floor.
    highUpDepth = 0.0,
    -- Middle of the head above its feet (head box of the PhysicsActiveCompoundComponent). Below floor + shieldMargin no blow counts.
    headCenterHeight = 3.45,
    shieldMargin = 0.3,
    -- Up and down: velocity towards the target height (gain), at most these speeds (m/s). maxSideSpeed keeps it in the middle of its pit.
    followGain = 8.0,
    riseSpeed = 5.0,
    sinkSpeed = 4.0,
    hitSinkSpeed = 8.0,
    deathSinkSpeed = 1.0,
    maxSideSpeed = 4.0,
    -- A move that takes longer than this ends anyway. A rise that ends more than upTolerance below its height: no attack, down again.
    maxMoveTime = 2.0,
    upTolerance = 0.5,
    -- Still up when it should change the pit (held by something): after this many seconds it is moved to the bottom of a pit anyway.
    stuckTeleportTime = 1.5,
    -- Holds it looking at the camera (omega strength). While it is up, it turns its head towards the player: at most lookMaxYaw degrees
    -- (the head stays near the play plane z -7, so it can be hit), the full turn when the player is lookRange m to the side, lookSpeed
    -- how fast it follows. headForward: the head in front of its feet (the mouth moves to the side by the turn).
    turnStrength = 6.0,
    lookMaxYaw = 20.0,
    lookRange = 8.0,
    lookSpeed = 4.0,
    headForward = 2.1,
    -- At the start of the fight the heads come up one after the other: extra wait per head, by chance in this range (seconds).
    startDelayMin = 0.5,
    startDelayMax = 3.0,
    -- Never pops up in a pit closer than this (x) to the player: it would lift him up.
    playerKeepAway = 2.0,
    -- Up, it stands still telegraphTime (the warning, Idle_2), then spits (Roar) and holds that pose spitTime. Then the head stays up
    -- for exposedTime of the phase: the window for the blows.
    telegraphTime = 0.7,
    spitTime = 0.6,
    -- Before it rises, it waits warningTime at the bottom of the new pit: warning particles at the hole (ParticleFxComponents of the head,
    -- by name: dust = low, fire = high), the sound "Rumble" and a little camera shake (0.15 light, 0.35 solid).
    warningTime = 0.9,
    warningLowName = "WarnLow",
    warningHighName = "WarnHigh",
    warningShakeLow = 0.08,
    warningShakeHigh = 0.15,
    -- The fire wave of a high head: one fireball per side, groundFireHeight above the floor, starting groundFireOffset beside the pit.
    groundFireHeight = 0.45,
    groundFireOffset = 1.4,
    groundFireSpeed = 10.0,
    groundFireLifeTime = 4.0,
    -- The walk (phases[].walkChance): the whole body comes out, turns to the side within walkTurnTime and walks with walkSpeed (m/s) to a
    -- free pit at least walkMinDistance away (better one where it crosses the player), turns back and goes down. Its body hurts the
    -- player between walkHitBack and walkHitFront (m along the walking direction from its feet) below walkHitHeight above its feet:
    -- jump over it (jump about 3.7 m). A blow: it flinches walkHitStun seconds and walks on. Clip "Walk" (clipSpeeds.Walk).
    -- It walks in the play plane walkZ (its body is then also solid for the player: he can land on its back), it gets there and back with
    -- walkZSpeed (m/s) while it turns, walkZTolerance: close enough.
    walkSpeed = 6.5,
    walkZ = -7.0,
    walkZSpeed = 4.0,
    walkZTolerance = 0.03,
    walkTurnTime = 0.8,
    walkMinDistance = 14.0,
    walkArriveDistance = 0.2,
    walkHitBack = -2.6,
    walkHitFront = 1.2,
    walkHitHeight = 2.1,
    walkHitStun = 0.5,
    walkStrikeCooldown = 1.0,
    walkStrength = 1.0,
    walkKnockbackHorizontal = 8.0,
    walkKnockbackUp = 6.0,
    -- A blow on the head: it goes down at once and stays down this much longer.
    hitHideBonus = 1.0,
    -- Now and then all hidden heads come up at nearly the same time (within chorusSpread seconds), every chorusInterval seconds.
    chorusIntervalMin = 12.0,
    chorusIntervalMax = 18.0,
    chorusSpread = 0.5,
    -- The fireballs: from the mouth (mouthHeight above its feet, mouthForward along the flight) in the play plane fireZ, aimed at the
    -- player's feet + aimHeight. They bounce like ping pong off walls, ledges, gates (fireBounceCategories, ray along the flight) and off
    -- the box of the arena (fireBounds: the gates x 19 / 84, the floor y 6 also over the pits, the ceiling y 20). fireRadius: the ball.
    -- Gone after fireLifeTime (the fire wave: groundFireLifeTime) or after fireMaxBounces bounces. A step longer than fireMaxStep in one
    -- frame is the teleport of the launch (no bounce).
    mouthHeight = 3.4,
    mouthForward = 2,
    fireZ = -7.0,
    aimHeight = 0.9,
    -- Aimed shots: random tilt +- aimJitter degrees, never flatter than aimMinSlope degrees (up or down by chance): they bounce at angles.
    aimJitter = 12.0,
    aimMinSlope = 25.0,
    fireLifeTime = 6.0,
    fireMaxBounces = 4,
    fireRadius = 0.3,
    fireMaxStep = 3.0,
    fireBounceCategories = "Platform+PitLid+BossAreaDoor",
    fireBounds = { minX = 19.0, maxX = 84.0, minY = 6.0, maxY = 20.0 },
    -- The hit: the player's body is playerHalfWidth to each side and playerHeight high (like updateProjectileHits), the fireball fireHitRadius.
    playerHalfWidth = 0.25,
    playerHeight = 1.3,
    fireHitRadius = 0.05,
    -- Damage of a fireball (factor on EnemyProfiles.BrachioBoss.strength) and the knockback.
    fireStrength = 1.0,
    fireKnockbackHorizontal = 7.0,
    fireKnockbackUp = 5.0,
    -- Per phase: index 1 while all heads live, 2 when one is defeated, 3 when two are defeated. hideMin..hideMax: the wait in the pit,
    -- fireCount fireballs fanned out by 'spread' degrees, fireSpeed m/s, exposedTime: how long the head stays up after spitting.
    -- highChance: how often a head comes up high (0..1), highAimedCount: aimed fireballs of a high head on top of its fire wave.
    -- walkChance: how often it comes out and walks to another pit instead (0..1, only one walker at a time, see the walk above).
    phases =
    {
        { hideMin = 2.2, hideMax = 4.0, fireCount = 2, spread = 20, fireSpeed = 10.0, exposedTime = 1.7, highChance = 0.25, highAimedCount = 1, walkChance = 0.2 },
        { hideMin = 1.8, hideMax = 3.2, fireCount = 2, spread = 24, fireSpeed = 11.5, exposedTime = 1.5, highChance = 0.3, highAimedCount = 1, walkChance = 0.25 },
        { hideMin = 1.4, hideMax = 2.6, fireCount = 3, spread = 22, fireSpeed = 13.0, exposedTime = 1.3, highChance = 0.35, highAimedCount = 2, walkChance = 0.3 }
    },
    -- The finale: the last head with at most energyFactor of its energy breaks out (a long roar high in a free pit: announceWarningTime,
    -- announceTime, announceShake) and hunts the player through the pits: always high, in the pit nearest to where the player will be
    -- after leadTime seconds (also right under him). There the eruption throws him away (eruptReach m to the side, if he is less than
    -- eruptHeight above the floor). Then fire wave + fireCount aimed fireballs. Every restEvery hunts it is tired and stays up restTime.
    -- A blow sends it down, the extra wait of hitHideBonus is scaled by hitHideFactor.
    finale =
    {
        energyFactor = 0.5,
        announceWarningTime = 1.5,
        announceTime = 2.0,
        announceShake = 0.5,
        hideMin = 0.4,
        hideMax = 0.8,
        hitHideFactor = 0.5,
        warningTime = 0.65,
        warningShake = 0.2,
        leadTime = 0.6,
        riseSpeed = 9.0,
        telegraphTime = 0.45,
        eruptReach = 1.8,
        eruptHeight = 1.5,
        eruptStrength = 1.0,
        eruptKnockbackHorizontal = 9.0,
        eruptKnockbackUp = 8.0,
        groundFireSpeed = 11.0,
        fireCount = 3,
        spread = 22,
        fireSpeed = 14.0,
        attackShake = 0.25,
        exposedTime = 1.0,
        restEvery = 3,
        restTime = 3.0
    },
    -- Playback speed per clip name (missing = 1). Walk: the legs to walkSpeed.
    clipSpeeds = { Walk = 3.2 }
};

-- What the heads of Level35 share (BrachioBoss.lua): the pits and who sits in which, the fireballs, the chorus. Set up by the first head
-- that connects, cleared when the last one disconnects.
BRACHIO_ARENA = BRACHIO_ARENA or { heads = {}, headCount = 0, occupant = {}, pits = nil, fires = nil, fightStarted = false, chorusTimer = 0,
                                   totalHeads = 0, aliveHeads = 0, leaderId = nil };

-- The red pterodactyl of Level30 (Pterodactyl2.lua, TagName Pterodactyl2, datablock Pterodactyl2): patrols along its waypoints and drops
-- eggs when the player is below it. It never flies away. One blow kills it (EnemyProfiles.Pterodactyl2).
PTERODACTYL2 =
{
    -- The box it may fly in (Level30: 90 x 30), and the depth plane. Its waypoints are clamped into it.
    minX = 3.0,
    maxX = 87.0,
    minY = 4.0,
    maxY = 27.0,
    z = -7.0,
    -- Other levels: their own box (scene name -> values that replace the ones above). Level31: the canyon hall between the wall at
    -- x 125 and the water maze at x 154, over the rope bridge (y 7..8).
    arenas =
    {
        Level31 = { minX = 126.0, maxX = 152.0, minY = 9.0, maxY = 25.0 }
    },
    -- Its patrol: the Node game objects "<its name>_0", "<its name>_1", ... (see Pterodactyl2.lua). Without them: its start x
    -- +- patrolHalfWidth at its start height. Put the waypoints about 3.5 m above the ground the player walks on: low enough to hit it
    -- with a jump (about 3.7 m), and inside the screen (camera 11 m away, Fovy 50: about 6 m above the player).
    patrolHalfWidth = 6.0,
    -- Below the MaxSpeed of its physics component (16).
    patrolSpeed = 5.0,
    goalRadius = 0.8,
    rotationSpeed = 10.0,
    -- The egg attack: while the player is below it (at most eggDropHalfWidth to the side, eggDropMinHeight..eggDropMaxHeight lower)
    -- it flies at eggDropSpeed and drops an egg every eggIntervalMS.
    eggDropHalfWidth = 2.5,
    eggDropMinHeight = 1.0,
    eggDropMaxHeight = 9.0,
    eggDropSpeed = 3,
    eggIntervalMS = { Normal = 700, Hard = 450 },
    eggLifeTimeMS = 1800,
    -- Only if it ever survives a blow: thrown back, then it patrols on.
    hitKnockbackHorizontal = 6.0,
    hitKnockbackUp = 4.0,
    hitStunTime = 0.5
};

-- The red crocodile in the water (CrocodileWater.lua, TagName CrocodileRed, datablock CrocodileRed in ToonCharactersExtra.material.json).
-- Lurks with only its eyes above the surface (eyeHeight above its feet) and swims to the x of the player at lurkSpeed. The player
-- within lungeReachX (x) and between lungeMaxDepth below and lungeMaxHeight above the surface: it sinks by sinkDepth for warnTime (the
-- "Telegraph" sound), then shoots up at riseSpeed until its feet are riseHeight below the surface and kicks (the attack of
-- EnemyProfiles.CrocodileRed, vertical reach attackReachVertical). Up for upTime: only then a blow hurts it, on the eyes it only
-- splashes (optional SimpleSoundComponent "Splash"). Then down again at sinkSpeed, at least lungeCooldown until the next lunge.
-- pools: per scene the water surface (y) and the x range it swims in.
CROC_WATER =
{
    eyeHeight = 1.45,
    lurkSpeed = 2.0,
    lungeReachX = 1.8,
    lungeMaxHeight = 1.5,
    lungeMaxDepth = 3.0,
    sinkDepth = 0.3,
    warnTime = 0.5,
    riseSpeed = 9.0,
    riseHeight = 0.6,
    lungeSpeedX = 3.0,
    attackReachVertical = 1.6,
    upTime = 1.4,
    sinkSpeed = 3.0,
    lungeCooldown = 1.5,
    firstLungeDelay = 1.0,
    turnStrength = 10.0,
    pools =
    {
        Level13 = { surfaceY = 3.5, minX = 50.8, maxX = 60.2 }
    }
};

-- The violet pterodactyl (Pterodactyl4.lua, TagName Pterodactyl4, datablock Pterodactyl4 in ToonCharactersExtra.material.json,
-- scale 1.1): the grabber. Patrols along its waypoints like the red one, but instead of eggs it grabs the player and carries him away.
PTERODACTYL4 =
{
    -- The box it may fly in and the depth plane. Its waypoints are clamped into it. Other levels: their own box in arenas (scene name).
    minX = 0.0,
    maxX = 1000.0,
    minY = 2.0,
    maxY = 60.0,
    z = -7.0,
    arenas =
    {
    },
    -- Its patrol: the Node game objects "<its name>_0", "<its name>_1", ... Without them: its start x +- patrolHalfWidth at its start
    -- height. About 6 m above the ground the player walks on.
    patrolHalfWidth = 6.0,
    patrolSpeed = 5.0,
    goalRadius = 0.8,
    rotationSpeed = 10.0,
    -- When it is hit outside the grab (dazed after letting go a blow kills it): thrown back, then it patrols on.
    hitKnockbackHorizontal = 6.0,
    hitKnockbackUp = 4.0,
    hitStunTime = 0.5,
    -- The grab (Pterodactyl4.lua GrabState / CarryState): the player on the ground below it (grabHalfWidth to the side,
    -- grabMinHeight..grabMaxHeight lower) and at least grabCooldown since the last grab: it swoops down at grabDiveSpeed (aims anew every
    -- retargetTime, gives up after grabDiveTime) and grabs him when its body is within grabRadius of the point carryHangDistance above
    -- his feet. Lifts him at carrySpeed until it is carryHeight above the ground he stood on and holds him there. After
    -- grabSwingsToRelease swings it lets go, sinks to dazedHeight (jump height) and is open for releaseTime. carryFlinchTime: the twitch
    -- after each swing.
    grabHalfWidth = 2.0,
    grabMinHeight = 2.0,
    grabMaxHeight = 8.0,
    grabCooldown = 6.0,
    grabDiveSpeed = 10.0,
    retargetTime = 0.25,
    grabDiveTime = 2.5,
    grabRadius = 0.9,
    carryHangDistance = 1.9,
    carrySpeed = 3.0,
    carryHeight = 5.0,
    grabSwingsToRelease = 5,
    carryFlinchTime = 0.3,
    dazedHeight = 3.2,
    releaseTime = 2.0
};

-- The yellow pterodactyl of Level30 (Pterodactyl3.lua, TagName Pterodactyl3, datablock Pterodactyl3): patrols around its place and swoops
-- down onto the player (like the dive of the boss of Level1). Two blows kill it (EnemyProfiles.Pterodactyl3).
PTERODACTYL3 =
{
    minX = 3.0,
    maxX = 87.0,
    minY = 4.0,
    maxY = 27.0,
    -- Other scenes have their own flight area (key: scene name). Level40: the whole level, but never down into the poisoned sea
    -- (the bottom of a dive may still go lower, to reach the player).
    arenas =
    {
        Level40 = { minX = 2.0, maxX = 708.0, minY = 25.0, maxY = 58.0 }
    },
    z = -7.0,
    -- Its patrol: its start x (editor position) +- patrolHalfWidth, at its start height.
    patrolHalfWidth = 5.0,
    -- Dives when the player is this close (x / y) and the pause after the last dive (diveCooldown) is over.
    -- Inside the screen (about 9 m to the side, 6 m above the player), so the player sees it before it dives.
    triggerDistanceX = 7.0,
    triggerDistanceY = 6.0,
    diveCooldown = 3.0,
    cruiseSpeed = 6.0,
    diveSpeed = 12.0,
    goalRadius = 0.8,
    rotationSpeed = 10.0,
    -- The dive, see PTERODACTYL: climbs diveApproachHeight over the player, starts diveArcRadius beside him, the lowest point is
    -- diveHeightOverPlayer above his feet (0.2: low enough for the club, see diveBottomSpeed).
    diveApproachHeight = 4.0,
    diveHeightOverPlayer = 0.2,
    -- Around the lowest point (player x +- diveSlowRange) it flies at diveBottomSpeed instead of diveSpeed, so it can be hit.
    diveSlowRange = 2.0,
    diveBottomSpeed = 8.0,
    diveArcRadius = 6.0,
    diveArcPoints = 12,
    runUpDistance = 3.0,
    -- Tearing a rope bridge in the dive (see RopeBridge.lua): the player is within this distance of the plank under him (x, and below /
    -- above its centre).
    tearReachX = 0.8,
    tearReachBelow = 0.5,
    tearReachAbove = 1.5,
    hitKnockbackHorizontal = 8.0,
    hitKnockbackUp = 4.0,
    hitStunTime = 0.6
};

-- A torn rope bridge (RopeBridge.lua): it is hung in again after repairDelay seconds, as soon as the player is more than clearDistance away
-- from it (x range of the bridge, its height). checkInterval: how often it looks for torn joints.
ROPE_BRIDGE =
{
    repairDelay = 4.0,
    clearDistance = 2.0,
    checkInterval = 0.25
};

-- A sound of the level from far away, now and then (AmbientSound.lua, the dinosaur call in Level30). Pauses in seconds.
AMBIENT_SOUND =
{
    firstPause = 8.0,
    minPause = 20.0,
    maxPause = 45.0
};

---------------------------------------------------------------------------------------------------
-- Acid frogs (Level13), Frog.lua only reads these values. A frog hops between the two waypoints of its AiPathFollowComponent
-- (the component only holds them, Activated false), higher than the player can jump. The player has to catch it while it sits.
-- Every touch hurts (EnemyProfiles.Frog, hurtsOnTouch). A blow costs energy and turns it around, without energy it dies.
---------------------------------------------------------------------------------------------------
FROG =
{
    -- Jump velocity up. The apex is hopUpVelocity^2 / (2 * gravity): 17.5 with the gravity 29.9 of the frog -> about 5.1 m.
    -- The player jumps with 15 (about 3.8 m), so he can not jump over a hopping frog.
    hopUpVelocity = 17.5,
    -- Sideways per hop at most this far. A shorter way to the waypoint makes a shorter hop.
    maxHopDistance = 3.0,
    -- Seconds it sits between two hops: the moment to hit it or to run past below it.
    groundTime = 0.9,
    -- After a blow on the ground it hops away after this short shock.
    hitHopDelay = 0.35,
    -- A waypoint this close counts as reached, the frog turns around.
    goalRadius = 0.5,
    -- Landed: at least this long in the air and almost no vertical speed anymore. After maxAirTime it counts as landed anyway.
    minAirTime = 0.3,
    landVelocity = 0.4,
    maxAirTime = 3.0,
    -- A hop that got less far than this did not get anywhere. Two of those in a row turn the frog around.
    stuckDistance = 0.2,
    -- Strength of the turn towards the hop direction (applyOmegaForceRotateTo).
    turnStrength = 10.0,
    -- Without two waypoints it hops this far to both sides of its start position.
    fallbackRange = 3.0,
    -- The body of the player for the acid touch (about 0.3 to each side, 1.4 high from the feet), plus a little tolerance.
    playerHalfWidth = 0.3,
    playerHeight = 1.4,
    touchTolerance = 0.15,
    -- The body of the frog for the acid touch: half its length (the mesh is 0.63 long) and its height from the feet. Its collision capsule
    -- in the scene (PhysicsRagDollComponentV2 CollisionSize 0.25 0.12 0.25, OffsetPosition 0 0.32 0) is a little smaller, so the player
    -- always gets close enough to be hurt.
    bodyHalfWidth = 0.32,
    bodyHeight = 0.62,
    -- Farther away from the player the frog just sits there.
    activeDistanceX = 30.0,
    activeDistanceY = 20.0
};

-- The stomp of the elephants (Elephant.lua, every scene with elephants, Level2: three of them). The player within stompRangeX (x) and
-- waveMaxDy (y) of an elephant, outside its kick reach: it rears up for rearTime (Elephant_Jump_Up, the "Telegraph" sound) and stomps
-- (Elephant_Land, optional SimpleSoundComponent "Stomp" and ParticleFxComponent "Stomp"). Every awake elephant within herdRadius /
-- herdMaxDy of it joins in, all stomp at the same moment. Each stomp sends a wave along the ground in both directions (waveSpeed m/s, up to
-- waveReach m): a player on the ground within waveMaxDy of its height is hit once when the front passes him. Jump over it! Damage =
-- strength of EnemyProfiles.Elephant times waveStrengthFactor. After the stomp it stands for recoverTime, at least stompCooldown until its
-- next one, the first one not before firstStompDelay after the start. A hit while it rears up breaks its stomp off.
ELEPHANT =
{
    stompRangeX = 10.0,
    rearTime = 0.9,
    recoverTime = 0.8,
    stompCooldown = 5.0,
    firstStompDelay = 2.0,
    herdRadius = 12.0,
    herdMaxDy = 3.0,
    waveSpeed = 9.0,
    waveReach = 9.0,
    waveMaxDy = 1.2,
    waveStrengthFactor = 0.6,
    waveKnockbackHorizontal = 5.0,
    waveKnockbackUp = 6.0,
    -- The visible earth hump of the wave (GroundWave.lua, game objects <elephant name>_WaveLeft / _WaveRight in the scene, each with
    -- ParticleFxComponents "Trail" / "Burst"). It starts waveStartDistance m beside the elephant. waveHeight / waveWidth / waveDepth: height
    -- above the floor, half length along it, half depth into the screen. waveGroundOffset moves it up / down.
    waveStartDistance = 0.6,
    waveHeight = 0.6,
    waveWidth = 0.7,
    waveDepth = 1.8,
    waveGroundOffset = 0.0
};

-- The rhino (Rhino.lua) leaves its path and runs after the player when it sees him, see below. A plain chase, no charge with wind-up.
RHINO =
{
    -- Sight: straight ahead only, at most sightDistance away and sightMaxDy higher or lower, nothing of sightBlockingCategories in between.
    sightDistance = 10.0,
    sightMaxDy = 1.5,
    eyeHeight = 0.8,
    -- The chase: runs after the player with runSpeed. Lost when he is more than loseDistance away (or loseMaxDy higher / lower) or after
    -- maxChaseTime seconds.
    runSpeed = 7.0,
    maxChaseTime = 8.0,
    loseDistance = 14.0,
    loseMaxDy = 3.0,
    -- After the blow, at a wall or an edge it turns round and runs the other way with awaySpeed for awayTime seconds, then back to its path.
    awayTime = 1.2,
    awaySpeed = 4.0,
    -- Strength of the turn towards the running direction (applyOmegaForceRotateTo).
    turnStrength = 10.0,
    -- Wall: free distance in front of it. Edge: no ground edgeCheckDistance ahead within edgeCheckDepth.
    wallCheckDistance = 1.6,
    edgeCheckDistance = 1.4,
    edgeCheckDepth = 1.5,
    -- No new chase before chargeCooldown seconds, the first one at the earliest firstChargeDelay seconds after the start.
    chargeCooldown = 2.5,
    firstChargeDelay = 1.0,
    sightBlockingCategories = "Platform+Default+Door+BossAreaDoor+Mechanics+Object+Slider+PuzzleSlider+Conveyor"
};

---------------------------------------------------------------------------------------------------
-- Lemurs on the ceiling (Level10, Level23), Lemur.lua only reads these values. A lemur hangs upside down under a ceiling (its gravity
-- points up) and walks to and fro between the two waypoints of its AiPathFollowComponent (the component only holds them, Activated false).
-- When the player will be below it, it chatters (Idle_2 + "Telegraph" sound), lets go and falls on him with a somersault. On the ground it
-- is a small fighter (EnemyProfiles.Lemur, Roll_In_Place as its blow). After a while or after some hits it jumps back up to the ceiling.
---------------------------------------------------------------------------------------------------
LEMUR =
{
    -- Walking speed along the ceiling and the pause at each end of the way.
    ceilingWalkSpeed = 1.2,
    endPauseTime = 1.0,
    -- A waypoint this close counts as reached.
    goalRadius = 0.3,
    -- Without two waypoints it walks this far to both sides of its start position.
    fallbackRange = 2.0,
    -- Drop: the player has to be at most dropMaxHeight below the lemur and, where he will be after the wind-up and the fall, at most
    -- dropTriggerX away sideways. The fall time is estimated from fallEstimateHeight. So a running player gets hit, a player who stops
    -- or turns at the chatter does not.
    dropTriggerX = 0.9,
    dropMaxHeight = 8.0,
    fallEstimateHeight = 4.0,
    -- Wind-up on the ceiling before it lets go (Idle_2 and the "Telegraph" sound): the warning for the player.
    telegraphTime = 0.35,
    -- A small push down when letting go, and the somersault from upside down to upright (or back when climbing) in about this time.
    dropPushVelocity = 2.0,
    flipTime = 0.45,
    -- After a drop it waits this long before it may drop again (only relevant after it climbed back).
    dropCooldown = 2.0,
    -- Landed: at least this long in the air and almost no vertical speed anymore. After maxAirTime it counts as landed anyway.
    minAirTime = 0.2,
    landVelocity = 0.5,
    maxAirTime = 3.0,
    -- The touch while falling: half the width and half the height of the lemur plus the player (about 0.3 to each side, 1.4 high).
    touchHalfWidth = 0.75,
    touchHalfHeight = 1.35,
    -- Centre of the body above its feet (Lemur.mesh is 1.13 high).
    bodyCenterHeight = 0.55,
    -- On the ground: running speed towards the player, the time until it climbs back up and the hits after which it flees up at once.
    groundRunSpeed = 3.5,
    groundTime = 6.0,
    climbAfterHits = 2,
    -- Jump back up: a push upwards (its gravity already points up) and the highest ceiling it climbs to.
    climbJumpVelocity = 4.0,
    climbMaxHeight = 8.0,
    -- Strength of the turn towards its direction (applyOmegaForceRotateTo, all axes: there is no up vector, it hangs upside down).
    turnStrength = 10.0,
    -- Farther away from the player it does not look for him.
    activeDistanceX = 30.0,
    activeDistanceY = 15.0,
    -- What blocks its view down to the player and what counts as a ceiling to climb to.
    sightBlockingCategories = "Platform+Default+Door+BossAreaDoor+Mechanics+Object+Slider+PuzzleSlider+Conveyor"
};

---------------------------------------------------------------------------------------------------
-- Stones circling around a stone block (Level14). The circle and the spin come from the MoveMathFunctionComponent of each stone
-- "OrbitStone_<n>" (the stone stands in the middle of its block "OrbitCenter_<n>", X-Function0 = r * cos(t), Y-Function0 = r * sin(t),
-- Speed0 = round speed, Rotation Axis0 = spin), so the radius is tried out in the editor. OrbitStone.lua only does the touch: every
-- touch hurts (EnemyProfiles.OrbitStone, hurtsOnTouch). It can not be destroyed.
---------------------------------------------------------------------------------------------------
ORBIT_STONE =
{
    -- Radius of the stone (Geoid Size 0.4) and the body of the player for the touch: about 0.3 to each side, 1.4 high from the feet.
    stoneRadius = 0.4,
    playerHalfWidth = 0.3,
    playerHeight = 1.4
};

---------------------------------------------------------------------------------------------------
-- The mandrill (Level14), Mandrill.lua only reads these values. It stays on its spot and throws stones (clones of the hidden
-- "MandrillStone", EnemyProfiles.MandrillStone) at the player.
---------------------------------------------------------------------------------------------------
MANDRILL =
{
    -- It throws while the player is this close (x and y distance). Further away it patrols between its waypoints.
    -- Attention: 16 x 8 covered nearly the whole screen, so it stood throwing all the time and was never seen walking.
    rangeX = 9.0,
    rangeY = 5.0,
    -- Seconds between two throws, after a hit at least throwIntervalAfterHit, and the first throw after the player came near.
    throwInterval = 1.5,
    throwIntervalAfterHit = 1.2,
    firstThrowDelay = 1.0,
    -- The throw: wind up (Success clip), then the stone leaves the hand, then the clip ends.
    -- The SpawnComponent spawns one interval (100 ms) after it is activated, so the stone appears in the hand at windupTime + 0.1 s.
    -- It is held there for holdTime (the clone is only seen a few frames after its spawn) and thrown at the release of the Throw clip
    -- (frame 13, 0.43 s): 0.25 + 0.1 + 0.08.
    windupTime = 0.25,
    holdTime = 0.08,
    followThroughTime = 0.5,
    -- Where the stone leaves the hand, in the local space of the mandrill (z = forward, its 'Default Direction'). At the release the
    -- hand of the Throw clip is in front of the shoulder. z stays a little outside the body capsule (radius 0.3), else the stone is
    -- pushed out of the mandrill.
    handOffset = Vector3(0, 0.85, 0.5),
    -- The flight: the time grows with the distance (throwSpeedX m/s sideways), between min and max. Aimed at the player's chest.
    throwSpeedX = 9.0,
    minFlightTime = 0.6,
    maxFlightTime = 1.3,
    aimHeight = 0.8,
    -- Spin of the flying stone (radians per second).
    stoneSpin = 12.0,
    -- A stone is removed on the ground (after minAirTime, when its fall of at least landSpeed m/s stops) or shortly after a hit.
    -- After stoneLifeTimeMS the SpawnComponent removes it in any case.
    minAirTime = 0.15,
    landSpeed = 1.5,
    removeAfterHitDelay = 0.1,
    stoneLifeTimeMS = 4000,
    -- Size of the stone (Geoid Size 0.18) and the body of the player for the hit.
    stoneRadius = 0.18,
    playerHalfWidth = 0.3,
    playerHeight = 1.4,
    -- Strength of the turn towards the player (applyOmegaForceRotateTo).
    turnStrength = 10.0,
    -- Close up it strikes with its arm (Throw clip without a stone): while the player is within meleeReachX sideways and meleeReachY
    -- above its feet (half of it below). The blow lands after meleeImpactTime, the swipe ends after meleeDuration, the next one not
    -- before meleeCooldown. Damage = strength of EnemyProfiles.Mandrill times meleeStrengthFactor.
    meleeReachX = 1.3,
    meleeReachY = 1.4,
    meleeImpactTime = 0.4,
    meleeDuration = 0.9,
    meleeCooldown = 1.0,
    meleeStrengthFactor = 1.0,
    meleeKnockbackHorizontal = 6.0,
    meleeKnockbackUp = 4.0,
    -- Walking between its waypoints (only with an AiPathFollowComponent with at least two waypoints, else it stands): m/s, and how
    -- close (x) a waypoint counts as reached.
    walkSpeed = 1.5,
    waypointReachX = 0.3
};

-- The mandrill on the hill (Level19), Mandrill2.lua only reads these values. It stands on its spot, faces down the hill (direction)
-- and lets a boulder (a clone of the hidden "Mandrill2Boulder", TagName Boulder, see BOULDER_HIT) roll down every interval seconds,
-- as long as the player is within rangeX / rangeY. Energy, hit reaction and death like the throwing mandrill (EnemyProfiles.Mandrill),
-- touching it hurts (melee values of MANDRILL).
MANDRILL2 =
{
    -- -1: down the hill to the left, 1: to the right. directionByScene wins for the scenes listed there.
    direction = -1,
    directionByScene = { Level19 = -1, Level25 = 1 },
    interval = 2.0,
    firstDelay = 1.0,
    rangeX = 30.0,
    rangeY = 20.0,
    -- The boulder appears this many seconds before the push (the clone comes about 0.35 s after the request and is shown then),
    -- it waits in front of the mandrill until the push at releaseTime of the Throw clip.
    readyLead = 0.7,
    releaseTime = 0.43,
    followThroughTime = 0.5,
    -- Where the boulder waits: in front of the mandrill (x in the direction of the hill) and up (its centre above the feet).
    -- x stays outside the body capsule (radius 0.3) plus the boulder radius.
    boulderOffsetX = 0.9,
    boulderOffsetY = 0.5,
    boulderRadius = 0.45,
    -- The push: start speed down the hill, the boulder rolls (spin = speed / radius). It is never faster than maxSpeed sideways,
    -- so it can still be jumped over on the steep part of the hill.
    pushSpeed = 3.0,
    maxSpeed = 6.0,
    gravity = -25.0,
    -- Removed after lifeTime seconds, when it lay slower than restSpeed for restTime seconds, or fell fallDepth below the mandrill.
    lifeTime = 15.0,
    restSpeed = 0.4,
    restTime = 1.0,
    fallDepth = 40.0,
    -- The duel: the first real blow of the player stops the boulders, the mandrill fights him close up (Mandrill2.lua). It guards: a blow
    -- from the front is blocked (ENEMY_FRONT_GUARD) and answered at once with its swipe. After every swipe it is open for duelOpenTime
    -- seconds (or until duelOpenHits blows hit), then it guards again. A player who stays in front of it without hitting is swiped after
    -- duelGuardAttackDelay. Farther than duelLeaveX away the duel ends and the boulders come again.
    duelGuardAttackDelay = 1.6,
    duelOpenTime = 1.2,
    duelOpenHits = 2,
    duelLeaveX = 14.0,
};

---------------------------------------------------------------------------------------------------
-- The ToonDeer (Level25), ToonDeer.lua only reads these values. It throws spears (clones of the hidden "ToonDeerSpear", LexyArrow.mesh,
-- EnemyProfiles.ToonDeerSpear) at the player. The spear flies straight (no gravity) and is aimed where the player will be: his sideways
-- speed times the flight time (leadFactor). So running does not help, only a jump in the last moment lets it fly below him.
-- Without waypoints it stands and turns to the player, with an AiPathFollowComponent (two waypoints or more) it patrols and throws only
-- when it looks at the player.
---------------------------------------------------------------------------------------------------
TOON_DEER =
{
    -- It throws while the player is this close (x and y distance).
    rangeX = 14.0,
    rangeY = 8.0,
    -- Seconds between two throws, after a hit at least throwIntervalAfterHit, and the first throw after the player came near.
    throwInterval = 2.2,
    throwIntervalAfterHit = 1.5,
    -- 2.0 (was 1.0): right after arriving in the level (e.g. from Level26 through the trapdoor) the player gets a moment first.
    firstThrowDelay = 2.0,
    -- The throw: the spear is requested (SpawnComponent, one interval of 100 ms), held in the hand for windupTime and then thrown.
    -- If the clone does not come within maxSpearWait, it is requested again after spearRetry. After the throw it pauses followThroughTime.
    windupTime = 0.5,
    maxSpearWait = 1.0,
    spearRetry = 0.6,
    followThroughTime = 0.4,
    -- Where the spear is held: the right hand raised above the shoulder (windup of the Throw clip), as factors of the height of the deer
    -- (getSize().y), local to the deer (x side, the right side is -x; y up; z forward along its 'Default Direction' 0 0 1).
    -- handOffset only if the size can not be read. See computeHandOffset in ToonDeer.lua.
    handHeightFactor = 0.8,
    handForwardFactor = 0.2,
    handSideFactor = 0.12,
    handOffset = Vector3(0, 1.0, 0.3),
    -- The centre of the held spear sits this far further along the aim (the hand grips it behind its middle). Keeps it out of the body
    -- capsule, else the spear is pushed out of the deer.
    spearGripForward = 0.35,
    -- Throws only when it really looks at the player: x of its forward direction times the side of the player at least this (0.9 = about
    -- 25 degrees). While it still turns no spear comes into the hand; if he jumps over it during the windup, the throw is broken off and
    -- tried again turnRetryDelay seconds after it has turned around.
    throwFacingDot = 0.9,
    turnRetryDelay = 0.3,
    -- The throw clip of ToonDeer.mesh (create_deer_throw_action.py). Without it Idle_2 is used.
    throwClip = "Throw",
    -- Aimed at the player's chest (above his feet).
    aimHeight = 0.7,
    -- Speed of the spear (m/s). The anticipation: the player's x velocity times the flight time times leadFactor, at most maxLead meters.
    -- leadFactor 1: hits a player running on at the same speed. Lower: easier.
    spearSpeed = 14.0,
    leadFactor = 1.0,
    maxLead = 6.0,
    -- Turns the mesh axis of LexyArrow.mesh to +x (the tip in the flight direction). If the spear flies sideways or backwards, change this
    -- (e.g. Degree(-90) or Vector3(0, 0, 1)).
    spearBaseOrientation = Quaternion(Degree(90), Vector3(0, 1, 0)),
    -- Removed after spearLifeTime seconds, when it got stuck (slower than spearSpeed * stuckSpeedFactor after minFlightTime) or shortly
    -- after a hit.
    spearLifeTime = 3.0,
    minFlightTime = 0.1,
    stuckSpeedFactor = 0.4,
    removeAfterHitDelay = 0.08,
    -- Size of the spear tip and the body of the player for the hit.
    spearHitRadius = 0.25,
    playerHalfWidth = 0.3,
    playerHeight = 1.4,
    -- Strength of the turn towards the player / the walk direction (applyOmegaForceRotateTo).
    turnStrength = 10.0,
    -- Patrol: m/s, and how close (x) a waypoint counts as reached.
    walkSpeed = 1.6,
    waypointReachX = 0.3,
    -- Running into the deer hurts: within touchReachX sideways and touchReachY above its feet, not more often than touchCooldown.
    -- Damage = strength of EnemyProfiles.ToonDeer times touchStrengthFactor.
    touchReachX = 0.9,
    touchReachY = 1.4,
    touchCooldown = 0.8,
    touchStrengthFactor = 1.0,
    touchKnockbackHorizontal = 6.0,
    touchKnockbackUp = 4.0,
    -- Spin when it is killed and thrown away (radians per second).
    deathSpin = 6.0,
    -- The clips are registered in ToonDeer.lua (registerAnimations), like in Pterodactyl.lua.
    -- No throw and no hit while one of these lies between the player and the deer / the spear (like SIGHT_BLOCKING_CATEGORIES of the stick).
    sightBlockingCategories = "Platform+Default+Door+BossAreaDoor+Mechanics+Object+Slider+PuzzleSlider+Conveyor"
};

---------------------------------------------------------------------------------------------------
-- The Ankylosaurus (area 4, jungle, Level39), Ankylosaurus.lua only reads these values (profile: EnemyProfiles.Ankylosaurus). It patrols
-- slowly and does not attack by itself: seeing the player it stops and watches him. After 1 or 2 hits (random) it strikes back with its
-- tail, at random Attack_2 (swipe, 30 damage) or Attack_3 (spin, 50 damage, throws the player far away). The impact time of each blow is
-- the player's window: a jump (only grounded players are hit) or out of the reach.
---------------------------------------------------------------------------------------------------
ANKYLOSAURUS =
{
    -- Patrol between the waypoints of its AiPathFollowComponent (m/s), a waypoint counts as reached this close (x).
    walkSpeed = 0.9,
    waypointReachX = 0.3,
    -- Stands this long at a waypoint, then turns around (Turn_L / Turn_R) for turnTime.
    waypointPause = 2.0,
    turnTime = 1.2,
    -- Strength of the turn (applyOmegaForceRotateTo).
    turnStrength = 6.0,
    -- It sees the player this far (x and y), only when it looks at him (forward.x * side >= sightFacingDot) and with a free line.
    -- Closer than noticeDistance (x) it notices him also behind its back.
    sightRangeX = 14.0,
    sightRangeY = 4.0,
    sightFacingDot = 0.5,
    noticeDistance = 3.0,
    eyeHeight = 1.0,
    playerChestHeight = 0.7,
    -- Not seen for this long: it walks on.
    lostTime = 2.0,
    -- The roar when it sees the player the first time in an encounter (afterwards it runs at him, the clip blends into the run).
    -- 1.8 (it stood too long).
    roarTime = 1.0,
    -- Hits until the tail blow: random between these.
    minHitsUntilCounter = 1,
    maxHitsUntilCounter = 2,
    -- Chance of Attack_3 (spin) instead of Attack_2 (swipe).
    spinChance = 0.5,
    -- Attack_2: fast turn and tail hit. Impact after swipeImpactTime (the player's window), reach of the tail (x both sides, y up).
    -- Damage = EnemyProfiles.Ankylosaurus.strength * swipeStrengthFactor (10 * 3 = 30).
    -- The player flew away long after the tail hit him. Attack_2 sweeps the tail past him at 0.15 .. 0.32 s of the clip
    -- (measured in Ankylosaurus.skeleton), formerly 0.5.
    -- Still far too late. The clip plays swipeClipSpeed times faster (0.28 s of the clip = 0.2 s), so the times below are
    -- real seconds: formerly 0.28 / 1.3.
    swipeClipSpeed = 1.4,
    swipeImpactTime = 0.2,
    swipeDuration = 0.95,
    swipeReachX = 3.0,
    swipeReachY = 1.8,
    swipeStrengthFactor = 3.0,
    swipeKnockbackHorizontal = 9.0,
    swipeKnockbackUp = 4.0,
    -- Attack_3: strong tail spin, throws the player far away (10 * 5 = 50).
    -- Attack_3 winds up until 0.5 s, the spin passes him at 0.55 .. 0.75 s (formerly 0.7).
    spinImpactTime = 0.62,
    spinDuration = 1.8,
    spinReachX = 3.8,
    spinReachY = 2.0,
    spinStrengthFactor = 5.0,
    spinKnockbackHorizontal = 20.0,
    spinKnockbackUp = 10.0,
    -- These values were lost in init.lua (Ankylosaurus.lua:523 'attempt to compare number with nil').
    -- Attack_1, the ram: the player stands in front of its head (on the side it looks to) within frontReachX of its middle and
    -- frontReachY in height. Lands at frontImpactTime, 10 * 2 = 20 damage, then at most every frontCooldown seconds (the first one
    -- after frontFirstDelay).
    -- It hit Lax 20-30 cm in front of its snout. frontReachX is now only where the bite STARTS (formerly 3.0, also the hit),
    -- it jumps at the player (lunge...) and the blow lands only within frontHitReachX of its middle (snout + half the width of the player).
    -- If it still hits from too far or misses a player right at its snout, tune frontHitReachX.
    frontReachX = 3.6,
    frontHitReachX = 2.7,
    frontReachY = 1.3,
    frontImpactTime = 0.45,
    -- The forward jump of the bite: from lungeStartTime (s after the start of Attack_1) until frontImpactTime it hops lungeUp (m/s, once)
    -- and runs at the player, at most lungeMaxSpeed (m/s), until lungeStopX (x from its middle) in front of him. Not over the edge of its platform.
    lungeStartTime = 0.15,
    lungeUp = 2.5,
    lungeMaxSpeed = 6.0,
    lungeStopX = 2.5,
    frontDuration = 1.1,
    frontStrengthFactor = 2.0,
    frontKnockbackHorizontal = 8.0,
    frontKnockbackUp = 4.0,
    -- Formerly 2.5 / 1.0. After the ram it swipes with the tail at once with this chance (player still within swipeReach).
    frontCooldown = 1.6,
    frontFirstDelay = 0.5,
    frontComboChance = 0.5,
    -- Jumped over it: the player above its back (within jumpOverReachX, at least jumpOverHeight above its feet), then within jumpOverMemory
    -- seconds down again (at most landHeight above its feet) within landReachX -> the tail at once, jumping over it is no trick.
    jumpOverReachX = 2.2,
    jumpOverHeight = 1.3,
    jumpOverMemory = 1.5,
    landHeight = 0.6,
    landReachX = 4.5,
    -- A hit that takes at least this much energy plays Damage_Heavy (heavyDamageDuration) instead of Damage_Light.
    heavyHitDamage = 40,
    heavyDamageDuration = 0.8,
    -- Charge (ChargeState: it should attack by itself): it has seen the player, he stands between chargeMinX and chargeMaxX
    -- away (x) and at most chargeMaxY higher / lower. First charge chargeFirstDelay seconds after it noticed him, then at most every
    -- chargeCooldown seconds.
    chargeFirstDelay = 1.5,
    chargeCooldown = 4.0,
    chargeMinX = 3.5,
    chargeMaxX = 11.0,
    chargeMaxY = 1.5,
    -- It only runs if there is ground this far in front of it and no wall (no run over the edge of its platform).
    chargeLookAheadX = 1.6,
    -- The warning: it snorts and scrapes this long (Roar), the player has this time to react.
    -- Formerly 0.7.
    chargeWindupTime = 0.45,
    -- Run speed (m/s, the walk is walkSpeed) and the longest run. At chargeStrikeX (x) from the player it stops and swipes with the tail.
    chargeSpeed = 4.5,
    chargeMaxTime = 3.0,
    chargeStrikeX = 2.2,
    -- Chase (ChaseState: it should run at Lax, it only stood): seen and at most chaseMaxY higher / lower, at least
    -- chaseStartX away (x): it runs at him with chaseSpeed (m/s) and steers. At chaseAttackX it stops and rams (Attack_1, frontReachX must
    -- be bigger). The charge above (with windup, faster) has priority when its cooldown is over.
    chaseSpeed = 2.8,
    chaseStartX = 3.0,
    chaseAttackX = 2.4,
    chaseMaxY = 1.5,
    -- Front armor (frontArmor in EnemyProfiles.Ankylosaurus): blows on its head are blocked and count towards the tail blow. After every
    -- tail blow it is open for openTime seconds (EnemyVulnerableEvent, the armor is off): it stands panting and does not attack, now every
    -- blow counts. Afterwards the armor is on again and the hits until the next tail blow start anew.
    openTime = 1.5,
    -- The clips are registered in Ankylosaurus.lua (registerAnimations), like in Pterodactyl.lua.
    -- It does not see the player through these (like ToonDeer).
    sightBlockingCategories = "Platform+Default+Door+BossAreaDoor+Mechanics+Object+Slider+PuzzleSlider+Conveyor"
};

---------------------------------------------------------------------------------------------------
-- Level42: the stampede (like the herd scene of the first Jurassic Park). TRexChase.lua (on the T-Rex) directs it,
-- HerdParasaurolophus.lua moves every animal of the herd itself. Both only read these values and share TRexChaseState.
--
--   1. From the scene start dinosteps1.wav every farStepInterval seconds, the ground shakes a little. Herd and T-Rex are hidden.
--   2. Lax beyond triggerX: Lax says sightLines, the herd runs from the right towards him (dino2.wav calls, herdMoving.wav loop),
--      the T-Rex right behind it. All as fast as Lax (his max speed times speedFactor). Every step of the T-Rex shakes the ground.
--   3. A parasaurolophus in his lane hurts (EnemyProfiles.Parasaurolophus), the T-Rex kills (EnemyProfiles.TRex). Both by BossStrikeEvent,
--      so a swing of the cudgel does not parry them. Ducked under (or right at) a game object with the TagName Obstacle he is hidden:
--      nothing hurts him. The animals of his lane jump over every Obstacle, the height is measured with rays (HerdParasaurolophus.lua).
--   4. The T-Rex runs into the tree (treeName, hinge joint), it falls slowly (explode2.wav, big shake), the T-Rex roars, turns and runs off
--      behind the trees towards -z.
--   5. T-Rex gone and the whole herd past: Lax shakes for shiverTime and says reliefLines. Only then doneFlag is set (world flag, saved
--      with the game): the scene never comes again. Lax dies before: it comes again with the next visit.
-- Categories: herd and T-Rex are "Herd", the obstacles "Obstacle". global.scene: Herd/Obstacle, Herd/Herd, Herd/Player, Weapon/Herd do
-- not collide. So nothing gets stuck, the hits are done by the scripts.
---------------------------------------------------------------------------------------------------
TREX_CHASE =
{
    doneFlag = "Level42_TRexChaseDone",
    trexName = "TRex_0",
    treeName = "tree_jng3_0",
    -- The animals of the herd: TagName.
    herdTagName = "Parasaurolophus",
    -- Game objects of these TagNames crumble when the herd / T-Rex passes (PhysicsCrumbleComponent), e.g. the posts.
    breakableTagNames = { "Obstacle", "Breakable" },
    breakReachX = 1.6,
    breakReachZ = 1.2,
    breakImpulse = 8.0,

    -- 0. The music of the stampede. Until the stampede is survived the level music (LEVEL_MUSIC Level42) is faded out
    -- (levelMusicFadeOutTime, also when it comes on from Level41). From musicStartX on (Lax walks to the right) the SimpleSoundComponent
    -- musicSoundName on the T-Rex starts (AudioJungle "Epic Action Trailer" by ProLuxeStudio, see THIRD_PARTY_LICENSES.md; it starts quietly
    -- and gets theatrical by itself), fade in/out = its FadeInFadeOut in the scene. Survived: it fades out and the level music fades in
    -- again (levelMusicFadeInTime). Only once: after that (doneFlag) the level has its normal music.
    musicStartX = 165,
    levelMusicFadeOutTime = 1.5,
    levelMusicFadeInTime = 4.0,
    musicSoundName = "ChaseMusic",
    musicFileName = "AJ_ProLuxeStudio_EpicActionTrailer.ogg",

    -- 1. Before the trigger.
    triggerX = 436,
    farStepInterval = 5.0,
    farStepShake = 0.08,

    -- 2. The chase. Speed = max speed of the player (PhysicsActiveComponent of Lax) * speedFactor, each animal * herdSpeedFactor +- speedJitter.
    speedFactor = 1.0,
    speedJitter = 0.03,
    sightLines = { "Uh... they're... they're all coming this way!", "Run, Lax!" },
    -- A step of the T-Rex: every stepInterval seconds (Run clip 0.8 s, two feet), the shake falls from stepShakeMax (next to Lax) to 0
    -- (stepShakeDistance away). The step sound every second step.
    stepInterval = 0.4,
    stepShakeMax = 0.45,
    stepShakeDistance = 40,
    -- The Run clip played too fast for the speed of the chase.
    trexAnimationSpeed = 0.7,
    herdAnimationSpeed = 1.2,

    -- 2b. The T-Rex runs BESIDE Lax in its own lane in the background (trexLaneZ), trexPaceOffsetX behind him, so it is on
    -- screen. Catching up it runs at most trexCatchUpFactor * the chase speed. trexPaceGain / trexLaneGain: how hard it steers to its place.
    -- Now and then (biteFirstDelay, then every biteIntervalMin..biteIntervalMax s, only when it is within biteStartRange of its place) it
    -- bites in from the side: warning (Roar clip + Call, biteWarnTime; the bite x follows where Lax will be at the bite while he runs on, turned back or stopped it stays), lunge into
    -- his lane (biteLungeTime, its middle stays biteHeadOffsetZ behind his lane, the head reaches in), bite (biteActiveTime), back to its
    -- lane (biteRecoverTime). Dodged: ducked, hidden, or more than biteReachX away from the bite x (turned back).
    -- Left of biteEndX it falls back (trexDropBackFactor * the chase speed) to the tree (and into its z) and waits there for Lax: hidden
    -- for treeHiddenTime s, it throws the tree; not hidden for treeWaitMax s, the herd runs him over (overrun).
    trexLaneZ = -16,
    trexPaceOffsetX = 3.0,
    trexCatchUpFactor = 2.0,
    trexPaceGain = 2.0,
    trexLaneGain = 3.0,
    trexLaneMaxSpeed = 6.0,
    biteFirstDelay = 2.0,
    biteIntervalMin = 3.0,
    biteIntervalMax = 5.0,
    biteStartRange = 4.0,
    biteWarnTime = 0.8,
    biteLungeTime = 0.45,
    biteLungeMaxSpeed = 14.0,
    biteHeadOffsetZ = 4.0,
    biteActiveTime = 0.25,
    biteRecoverTime = 0.9,
    biteReachX = 1.6,
    biteEndX = 150,
    -- Lax stands still stallTime s (slower than stallSpeed m/s on x, ducked too): the herd runs into his lane and hurts him, hidden
    -- under a log pile too. He runs again for stallReleaseTime s: the herd goes back into its lanes. Not while the T-Rex falls back to the tree.
    -- Only stallLaneShare of the animals (rolled per animal) turn into his lane, single ones run at him.
    stallTime = 4.0,
    stallSpeed = 1.0,
    stallReleaseTime = 0.6,
    stallLaneShare = 0.4,
    -- Lax ducked eatTime s in a row during the chase (not at the tree, there hiding is the plan): the T-Rex eats him. Warning (Roar clip +
    -- Call, eatWarnTime s), lunge into his lane (biteLungeTime, it follows him), then he is gone (killPlayerSwallowed in PrehistoricLax.lua:
    -- hidden, no ragdoll, no blood) and the death goes on as usual. Can he not be eaten right now (lucky star), the next try comes after
    -- eatRetryTime s.
    -- eatClip: the clip of TRex.mesh for it, a bite low to the ground; as long as the mesh does not have it, the normal "Bite".
    eatTime = 10.0,
    eatWarnTime = 0.6,
    eatRetryTime = 1.0,
    eatClip = "Bite_Low",
    -- The clip of the T-Rex by its speed on x: below trexIdleSpeed m/s Idle (standing, turning), below trexWalkSpeed Walk, else Run.
    trexIdleSpeed = 1.0,
    trexWalkSpeed = 4.5,
    -- Dust of the stampede (TRexChase.lua). dustCloudName: game object with the FogCloudComponent (brown puffs, stirred by Category Herd);
    -- once the herd ran dustCloudDelay s in its lanes, it fades in to dustCloudDensity in dustCloudFadeInTime s and out in
    -- dustCloudFadeOutTime s after the last animal. Its box hangs dustCloudTrailX m behind the middle of the running animals (they run to
    -- -x) and follows them with dustCloudFollowSpeed (1/s); centre dustCloudOffsetY m above Lax, in the depth dustCloudZ (herd lanes).
    -- The dust at the feet is the ParticleFxComponent "Dust" of every animal and of the T-Rex (template HerdDustTrail).
    dustCloudName = "HerdDust_Level42",
    dustCloudDensity = 0.18,
    dustCloudDelay = 2.5,
    dustCloudFadeInTime = 4.0,
    dustCloudTrailX = 4.0,
    dustCloudFollowSpeed = 3.0,
    dustCloudFadeOutTime = 3.0,
    dustCloudOffsetY = 2.5,
    dustCloudZ = -14.0,
    trexDropBackFactor = 0.6,
    treeHiddenTime = 1.0,
    treeWaitMax = 6.0,

    -- 3. Hits. x: from the middle of the animal, y: above the feet of the animal (the T-Rex bite too), z: how far the lane of the animal may
    -- be away from Lax (the T-Rex: only for breaking things).
    trexReachX = 4.0,
    trexReachY = 6.0,
    trexReachZ = 3.0,
    herdReachX = 1.7,
    herdReachY = 2.4,
    herdReachZ = 1.0,
    -- Hidden: ducked and an Obstacle above him (ray hideRayUp m) or its middle closer than hideReachX / hideReachZ.
    hideRayUp = 4.0,
    hideReachX = 1.8,
    hideReachZ = 4.0,

    -- Jumps of the herd: rays lookAhead m in front at every height of jumpRayHeights (above its feet), the top of the obstacle by rays from
    -- above, jumpMargin above it.
    lookAhead = 12.0,
    jumpRayHeights = { 0.4, 1.0, 1.6, 2.2 },
    jumpMargin = 0.8,
    maxJumpSpeed = 16.0,
    -- Calls (dino2.wav) of every animal: the first one callFirstMin..callFirstMax s after the start, then every callMin..callMax s.
    callFirstMin = 0.2,
    callFirstMax = 3.0,
    callMin = 4.0,
    callMax = 8.0,
    -- The animal with the herd sound (herdMoving.wav, loop) is this one.
    herdSoundName = "Parasaurolophus_6",
    -- The herd runs herdSpeedFactor * the chase speed (it overtook Lax), its yaw is held with herdTurnStrength. Left of
    -- herdExitX (before the ice slide) or off the screen behind Lax it turns off into the forest (-z) in herdTurnTime s and is hidden
    -- behind herdLeaveZ (at the latest after herdLeaveMaxTime s).
    -- Faster than Lax again, the herd passes him in its own lanes.
    herdSpeedFactor = 1.15,
    herdTurnStrength = 4.0,
    herdExitX = 60,
    herdTurnTime = 1.0,
    herdLeaveZ = -26,
    herdLeaveMaxTime = 5.0,
    -- The lanes of the herd, never the lane of Lax (z -7), so only the T-Rex hurts him (herdReachZ 1.0).
    -- -9.5 still breaks the posts (z -8.5, breakReachZ). Animals of the scene take the nearest lane. herdLaneGain / herdLaneMaxSpeed: how
    -- hard it steers into its lane (overrun: into the lane of Lax).
    herdLanesZ = { -9.5, -12, -15.5, -18.5 },
    herdLaneGain = 3.0,
    herdLaneMaxSpeed = 6.0,
    -- The picture: herdViewHalfWidth m to each side of Lax in his lane (GameCamera Fovy 65, 16:9), the camera herdViewDistance m in front of
    -- his lane (OffsetPosition z of CameraBehaviorFollow2DComponent). A lane further back shows proportionally more (z -18.5 about twice
    -- as much). Off the screen = that half width + herdOffScreenMargin, in the depth of the animal.
    herdViewHalfWidth = 12.5,
    herdViewDistance = 11.0,
    herdOffScreenMargin = 3.0,
    -- An animal off the screen left of Lax waits hidden 0..herdStreamDelayMax s and comes again off the screen right of him
    -- (+ 0..herdSpawnSpread m, at most x herdSpawnMaxX), until the T-Rex leaves. So the herd is a steady stream, about all 12 animals around
    -- Lax, coming and going, not one wave after the other. Off the screen right of Lax it runs herdCatchUpFactor faster.
    herdStreamDelayMax = 2.5,
    herdSpawnSpread = 6.0,
    herdCatchUpFactor = 1.8,
    herdSpawnMaxX = 545,

    -- 4. The tree. From treeSlowDistance (x of the T-Rex minus x of the tree) on it walks with treePushSpeed (Walk clip) and waits
    -- treeRamDistance in front of treeContactDistance (there its head touches the tree). Lax hidden: it rams the tree, runs treeRamDistance
    -- in treeRamTime with the clip treeRamClip ("Bite" = with the head, "Stomp" = a kick), the hit shakes with treeRamShake. Then the tree
    -- falls: starts with treeStartOmega rad/s, then like a falling pole of treeLength m. Down at treeFallAngle degrees, or after
    -- treeFallTimeout s when something blocks it.
    treeSlowDistance = 9.5,
    treeContactDistance = 5.5,
    treePushSpeed = 1.5,
    treeRamDistance = 2.0,
    treeRamTime = 0.35,
    treeRamClip = "Bite",
    treeRamShake = 0.5,
    treeStartOmega = 0.25,
    treeLength = 15.0,
    treeFallAngle = 82,
    treeFallTimeout = 4.0,
    crashShake = 1.0,
    crashHitstop = 0.08,
    -- Roar (Roar clip + trexCall.ogg), then the turn: it turns on the spot to -z (Walk_Turn_Right_InPlace clip, turnStrength) and speeds
    -- up within turnTime to leaveSpeed m/s (Run). Gone behind leaveZ. It leaves through the gap in the trees of Platform_Jungle_0
    -- (its attribute Tree Gaps X in Level42.scene).
    roarTime = 2.0,
    turnTime = 2.0,
    turnStrength = 4.0,
    leaveSpeed = 7.0,
    leaveZ = -38,

    -- 5. After it. As soon as the T-Rex is gone and no animal runs within reliefClearDistance m of Lax, he shakes for shiverTime: his velocity
    -- on x flips between +-shiverSpeed shiverFrequency times a second, and he says reliefLines.
    reliefClearDistance = 10,
    shiverTime = 2.0,
    shiverSpeed = 0.6,
    shiverFrequency = 15,
    reliefLines = { "Olek, I'm shaking like a fish! Phew, that was close." },

    -- 6. No items during the chase (no lucky star, no bomb). From the trigger on 'Use' on an item only gets one of these
    -- lines, a lucky star that still runs is taken away (cancelLuckyStar in PrehistoricLax.lua). Free again when the scene is over.
    itemLockLines = { "I'm way too nervous to dig through my pockets now!", "No time to rummage for items!" },
    -- 7. Lax runs past the hiding place to the left (x of Lax < overrunX, 1 m left of the log pile, not hidden): the deadly chase (see 9.),
    -- the herd gets faster by overrunSpeedFactor and runs him over.
    overrunX = 75,
    overrunSpeedFactor = 1.6,
    -- 8. Lax runs on to the right after the trigger, against the herd (x of Lax > triggerX + wrongWayDistance): he must never get through
    -- (the elder and the save point are over there). The deadly chase (see 9.), hiding under a log pile does not help here.
    wrongWayDistance = 15,
    -- 9. The deadly chase (7. and 8.): the whole herd turns into his lane (at most deadlyLaneMaxSpeed m/s on z), every animal that ran past
    -- him off the screen comes again at once off the screen right of him (+ 0..deadlySpawnSpread m, at most x deadlySpawnMaxX), right in his lane.
    -- A hit is deadly (strength * deadlyStrengthFactor) and reaches deadlyReachY high, so jumping over an animal does not save him. The
    -- animals only turn off at deadlyExitX (before the ice slide), while he lives. It stays until he dies, the next visit plays it again.
    deadlyLaneMaxSpeed = 14.0,
    deadlySpawnSpread = 3.0,
    deadlySpawnMaxX = 560,
    deadlyStrengthFactor = 1000,
    deadlyReachY = 4.5,
    deadlyExitX = 36
};

-- Level42, right of the wooden wall SM_PROP_wall_wood_0: the elder builds a save point (ElderSavepointLevel42.lua on the game object
-- SavepointElder). He stands turned sideways to the sphere SavepointBuild_Level42 (MeshConstructionComponent, axis Y, buildTime seconds)
-- and works on it with buildClips (the first one his mesh has). The real save point Savepoint_Level42 (beats with the music, see
-- SavePoint.lua) is hidden and locked (SavepointLock) until the sphere is complete.
-- The real save point and the sphere come exactly to the place of the elder in the editor (its height above the ground as in the
-- editor), the elder stands directly in front of it at its edge, diagonally right and towards the camera. elderOffsetX/elderOffsetZ
-- move him further away from the edge (x to the right, z towards the camera; negative values closer).
-- The first time the player comes triggerDistance m near the save point (below triggerMaxY), so after he went through the wooden wall:
--   1. The player is locked and thinks laxThought (after laxThoughtDelay seconds).
--   2. The sphere builds up from the bottom to the top in buildTime seconds, then the real save point takes its place.
--   3. talkDelay seconds after the save point is complete the elder turns to Lax and says elderLines, one after the other.
--   4. The player is free again and can save, the elder flies up and away (flyOutTime).
-- Only once (world flag 'flag', part of the save game): afterwards the save point stands there complete and the elder is gone.
ELDER_SAVEPOINT =
{
    flag = "SavepointElder_Level42",
    savepointName = "Savepoint_Level42",
    buildName = "SavepointBuild_Level42",
    triggerDistance = 3.5,
    elderOffsetX = 0.3,
    elderOffsetZ = 0.3,
    triggerMaxY = 32.0,
    buildTime = 30.0,
    talkDelay = 1.0,
    buildClips = { "fixing", "cast-01", "spell-01" },
    laxThoughtDelay = 1.5,
    laxThought = "Interesting... how does the elder know how to build something like that?",
    elderLines =
    {
        "Oh, Lax, how long have you been standing there?",
        "Well, never mind. Something is wrong with Emma. Go and have a look..."
    },
    flyOutTime = 2.5
};

-- Level42, the fight against the hypnotized Emma (Level42/EmmaFightLevel42.lua on EmmaFight_Level42, TagName EmmaHypnotized, see
-- EnemyProfiles.EmmaHypnotized). Lax comes down into the pit right of the SlideUp stairs:
--   1. At triggerX (and below triggerMaxY) the gate 'gateName' closes the way back to the SlideUp, Lax stands still (talk) and says
--      introLaxLine. Emma runs to him (navmesh, AiNavChaseComponent2D), her first blow misses: Lax jumps away with a salto
--      (playerDodgeJump, dodge*), Emma cries emmaIntroLine, Lax says introLaxAnswer. Then he is free and the fight begins.
--   2. She can not be beaten (energy), she chases him and strikes at random with the clips of attackClips (strength 20 in the profile).
--      Every Lax hit pushes her pushDistance away from him (in pushTime) and she flinches (damageTime). Hurt = Argh.ogg with a pitch
--      between hurtPitchMin and hurtPitchMax.
--   3. Every pauseInterval seconds she stops for pauseTime, stands normally and says pauseLine.
--   4. Lax in the water: she waits at the edge. After hintTime seconds of the fight Lax has the idea (hintLine), once.
--   5. Lax at the gate: he says one of gateLines (gateLineCooldown).
--   6. Pushed over the edge of Platform Block_63 into the pool (x > waterX, y < waterMaxY): splash, she floats (floatDepth under
--      surfaceY) and comes to (waterLines). The screen fades out, she is gone, the gate opens, it fades in.
-- Lax dies: the scene starts again, the whole fight too. Once Emma is in the water (world flag 'flag', part of the save game) she never
-- appears in Level42 again.
EMMA_FIGHT =
{
    flag = "Level42_EmmaFightDone",
    gateName = "EmmaFightGate",
    triggerX = 581.0,
    triggerMaxY = 6.0,
    -- She runs towards Lax first, he greets her only when she is at most greetDistance away (on the screen), at the latest after
    -- comeInTimeout seconds.
    greetDistance = 9.0,
    comeInTimeout = 10.0,
    chaseSpeed = 5.5,
    introLaxLine = "Hey Emma, what's up??",
    introApproachTimeout = 12.0,
    dodgeStartDistance = 1.8,
    dodgeDelay = 0.25,
    dodgeVelocityX = 5.0,
    dodgeVelocityUp = 9.0,
    dodgeTime = 0.45,
    emmaIntroLine = "Ahhh!",
    introLaxAnswer = "Whoa, what's going on? Did I make you angry?",
    introAnswerDelay = 0.9,
    introAnswerTime = 2.5,
    attackClips = { "Girl 1 Punch", "Girl 1 Light Kick", "Girl 1 Heavy Kick" },
    pushDistance = 0.5,
    pushTime = 0.15,
    damageTime = 0.45,
    hurtPitchMin = 0.88,
    hurtPitchMax = 1.15,
    pauseInterval = 10.0,
    pauseTime = 3.0,
    pauseLine = "What is wrong with me??",
    hintTime = 30.0,
    hintLine = "Ah, maybe a cold shower will bring Emma back to her senses!",
    gateLines =
    {
        "First I have to bring Emma back to normal.",
        "What is wrong with Emma?",
        "Emma needs help!"
    },
    gateLineDistance = 1.5,
    gateLineCooldown = 6.0,
    -- In the pool (Pool_Level42, x 640..659, water y 0..3): her body right of waterX and below waterMaxY (under the ground of the arena).
    waterX = 639.6,
    waterMaxY = 3.6,
    surfaceY = 3.0,
    floatDepth = 1.15,
    splashDelay = 1.2,
    waterLines =
    {
        "Ahh... what happened?",
        "Why am I swimming in my clothes?"
    },
    itemLockLines = { "No time for items, Emma is after me!", "Not now, Emma is attacking me!" },
    -- 7. After the fade out, the first time only, the elder's revelation (LEVEL42_REVELATION). Then Emma teaches Lax karate on Platform
    --    Block_63, see EmmaFightLevel42.lua. After the revelation she starts with introLineAfterRevelation, else with introLine.
    --    Lax can only press keys meanwhile (KarateLesson.active: no walking, no map, no verbs, no punch). For each step Emma shows the
    --    kick and says demoLine ({ACTION} etc. become the button of the current mapping, resolveButtonTags). The right key: Lax kicks too,
    --    says laxLine, Emma explains (explainLine). Any other key: one of wrongLines and she shows it again.
    --    Then the black belt (giveBlackBelt, ABILITY_BLACK_BELT = the lesson is done), Emma says goodbye, fade, she is gone, the gate opens.
    --    Left in the middle of the lesson: the next time Lax comes to triggerX it starts again (the fight does not).
    lesson =
    {
        emmaPosition = Vector3(634.0, 7.0, -7.0),
        laxPosition = Vector3(631.8, 7.0, -7.0),
        startDelay = 1.0,
        introLine = "Lax! Sorry... I was not myself. Let me make it up to you: a little karate lesson!",
        introLineAfterRevelation = "So, ready? Here comes the first trick!",
        demoTime = 1.3,
        laxLineDelay = 0.9,
        steps =
        {
            {
                kind = "heavy",
                action = "ACTION",
                demoLine = "This is the heavy kick. Now you! Press {ACTION}!",
                laxLine = "Cool!",
                explainLine = "You're a natural! The heavy kick throws enemies away from you. But then your leg needs 20 seconds to recover."
            },
            {
                kind = "light",
                action = "ATTACK_2",
                demoLine = "And now the light kick. Press {ATTACK_2}!",
                laxLine = "Easy!",
                explainLine = "The light kick stuns an enemy for a moment, so it can't move and you can finish it off!"
            }
        },
        wrongLines = { "That was wrong!", "Not like that!", "No, no, watch again!" },
        beltLine = "You have earned this: the black belt!",
        goodbyeLine = "And now I need dry clothes. See you, Lax!",
        goodbyeTime = 2.0
    }
};

-- Level42, the elder's revelation. After Emma fell into the pool (EMMA_FIGHT, item 7) EmmaFightLevel42.lua pushes 'state' in the dark,
-- once per run (world flag 'flag'), only in the real game. Its script (Level42BehindTheScenes/Level42BehindTheScenes_MainGameObject.lua):
--   partOne   the elder floats down to Lax and Emma, they talk. Then the screen goes dark and 'spaceState' is pushed on top.
--   space     Level42Space/Level42Space_MainGameObject.lua: the planet of the elder turns in space (planetLines as subtitles), then
--             his spaceship lifts off and flies away (shipLines). The screen goes dark and the state pops itself.
--   partTwo   back at the pool: the rest of the talk. Then the screen goes dark, the state pops, the GameState comes back and Emma
--             starts her karate lesson lessonDelay seconds later.
-- Every line: speaker ("elder", "lax", "emma"), to (who he talks to, the others look at the speaker; nil = to the viewer), text
-- (English, German.txt has the translation) and optionally gesture (a clip of the speaker, played once when the line comes up).
LEVEL42_REVELATION =
{
    state = "BehindTheScenesLevel42State",
    spaceState = "BehindTheScenesLevel42SpaceState",
    flag = "BehindTheScenes_Level42",
    lessonDelay = 1.5,
    -- The elder floats down from elderStartHeight above his place on the block, in elderDescendTime seconds, starting at elderDescendDelay.
    elderStartHeight = 8.0,
    elderDescendDelay = 0.8,
    elderDescendTime = 2.5,
    -- The first line comes firstLineDelay seconds after the start, the screen goes dark lineEndHold seconds after the last line of a part.
    firstLineDelay = 1.5,
    lineEndHold = 0.8,
    -- How quickly the characters turn to whoever talks, and how much they turn towards the viewer meanwhile (0 = face to face).
    turnSpeed = 6.0,
    lookToViewer = 0.45,
    partOne =
    {
        { speaker = "lax", to = "emma", text = "Good that you're yourself again!" },
        { speaker = "elder", to = "lax", text = "That was Luizius. He hypnotized her, the rascal." },
        { speaker = "lax", to = "elder", text = "Elder, what is all this here, actually? Why can you build stargates and save points and all that?" },
        { speaker = "elder", to = "lax", text = "Oh, that is a long story..." },
        { speaker = "elder", text = "It is time for a revelation.", gesture = "joy-01" }
    },
    partTwo =
    {
        { speaker = "elder", to = "lax", text = "Then I met all of you, and you took me into your community." },
        { speaker = "elder", to = "lax", text = "Luizius, on the other hand, is obsessed with power. He wants to make everything even more primitive, so that he can be the ruler!" },
        { speaker = "elder", to = "lax", text = "Apparently he found the DNA of dinosaurs and other critters and brought them back." },
        { speaker = "elder", to = "lax", text = "That is why I use my knowledge to help you with your task, Lax." },
        { speaker = "elder", to = "lax", text = "I am too old for it, but you are being trained, so that one day you can keep law and order." },
        { speaker = "lax", to = "elder", text = "Wow, what a story! I'm speechless!!" },
        { speaker = "lax", to = "elder", text = "But why do you wear such old clothes?" },
        { speaker = "elder", to = "lax", text = "I just don't want to stand out, haha.", gesture = "joke" },
        { speaker = "lax", to = "emma", text = "Emma, did you know about this?" },
        { speaker = "emma", to = "lax", text = "Yes! The elder let Agathe and me in on it, so that we can help him prepare you for your task." },
        { speaker = "emma", to = "lax", text = "You fought well against me, but all you did was punch. I'll teach you a few new tricks!" },
        { speaker = "lax", to = "emma", text = "Cool! Then I'll get the black belt...", gesture = "Boy 1 Wave" }
    },
    -- The space scene. Subtitles: every line stays speechDurationFor(text) + subtitleHold seconds.
    space =
    {
        subtitleHold = 1.5,
        firstLineDelay = 2.0,
        planetLines =
        {
            "I am one of the last survivors of a highly advanced civilization.",
            "But Luizius and I were banished, because our technology made more and more people superfluous.",
            "The council was right!"
        },
        shipLines =
        {
            "So we flew to this planet with a spaceship, to lead a simpler life."
        },
        -- Shot 1: the camera looks at the planet from planetCameraDistance (from its centre), turned planetCameraSunAngle degrees around
        -- the up axis away from the sun direction (so the day/night border is in the picture), lifted by planetCameraHeight.
        planetName = "Eri",
        planetCameraDistance = 9500.0,
        planetCameraSunAngle = 50.0,
        planetCameraHeight = 1500.0,
        -- Shot 2: the camera stands beside the ship (in the frame of the turning planet: shipCameraSide along the wings, shipCameraUp along
        -- the ship's up, shipCameraBack behind it) and follows it. The ship rises shipLiftHeight in shipLiftTime, then it speeds up
        -- (shipStartSpeed, shipAcceleration) forward and up (shipClimb = how much up per forward). The shot lasts at least shipShotTime.
        shipTagName = "Level42SpaceShip",
        shipCameraSide = 70.0,
        shipCameraUp = 25.0,
        shipCameraBack = 90.0,
        shipDarkTime = 1.0,
        shipLiftHeight = 40.0,
        shipLiftTime = 3.0,
        shipStartSpeed = 5.0,
        shipAcceleration = 22.0,
        shipClimb = 0.6,
        shipShotTime = 9.0
    }
};

-- True while Emma's karate lesson runs (EmmaFightLevel42.lua): the player script lets only the kicks through. 'or', init.lua runs several
-- times per scene start.
KarateLesson = KarateLesson or { active = false };

-- The karate of the black belt (PrehistoricLax.lua, Karate). The kicks are non looping overlays from overlayBone, the hit is checked once at
-- hitStart (clip progress 0..1) for every enemy in front of Lax: up to 'reach' ahead (behindReach behind his middle) and reachVertical.
--   heavyKick  the action key, tapped (shorter than tapTime, held longer it is the charged spin of the sword): damage fixed (the light one
--              follows the strength like the punch, damageFactor), at least minDamageFactor times a punch. Throws far (knockbackFactor),
--              goes through front / back / head armor (pierceArmor, not through ENEMY_SHIELDED). Then rechargeTime seconds until the next one,
--              the bar barWindowName of the MainGameObject (global.scene) fills up meanwhile.
--   lightKick  the second attack key: stuns stunTime seconds (bosses bossStunTime), then cooldown seconds until the next one.
KARATE =
{
    beltResource = "BlackBeltItem",
    overlayBone = "Boy 1 Pelvis",
    tapTime = 0.3,
    behindReach = 0.3,
    kickTimeout = 2.5,
    heavyKick =
    {
        animation = "ANIM_ATTACK_2",
        speed = 1.0,
        hitStart = 0.4,
        damage = 50,
        minDamageFactor = 2.5,
        knockbackFactor = 2.5,
        pierceArmor = true,
        reach = 1.8,
        reachVertical = 1.3,
        rechargeTime = 20.0
    },
    lightKick =
    {
        animation = "ANIM_ATTACK_3",
        speed = 1.2,
        hitStart = 0.35,
        damageFactor = 0.5,
        knockbackFactor = 0.3,
        stunTime = 1.5,
        bossStunTime = 0.5,
        reach = 1.6,
        reachVertical = 1.2,
        cooldown = 3.0
    },
    barWindowName = "KarateWindow",
    barTextName = "KarateText",
    barProgressName = "KarateProgress",
    barCaption = "Heavy Kick",
    barReadyCaption = "Heavy Kick ready",
    barReadyShowTime = 1.5
};

-- What TRexChase.lua and HerdParasaurolophus.lua share. Attention: 'or', init.lua runs several times per scene start, see Session.
-- TRexChase.lua sets it up again in its connect.
TRexChaseState = TRexChaseState or {};

-- Items locked by a scene (e.g. the stampede of Level42): 'Use' on an item in the inventory only says one of 'lines'
-- (useSelectedItemOnSelf in PrehistoricLax.lua), and the monk does not meditate when Lax ducks (updateMonk). nil = free.
-- Attention: 'or', init.lua runs several times per scene start.
ItemLock = ItemLock or { lines = nil };

function lockItems(lines)
    ItemLock.lines = lines;
end

function unlockItems()
    ItemLock.lines = nil;
end

---------------------------------------------------------------------------------------------------
-- Boredom (BoredState in PrehistoricLax.lua, like the units in Warcraft 2): Lax stands still without input for firstDelay
-- seconds -> he does one of the acts on his own, then again every repeatDelayMin .. repeatDelayMax seconds. Shuffled, none repeats before
-- all were played. Any input ends it.
-- An act: clip (Idle, TurnLeft, TurnRight, LookBack, LookSide, FightStance, Wave; a missing clip = Idle), time = seconds the clip
-- plays (the clip lengths of PrehistoricLaxBoy.mesh), loop = the clip loops for that time, line = what he says (voice over: German.txt,
-- audio tags like [yawns] only there, the text here is without them). A new act is just a new line here + its line in German.txt.
BOREDOM =
{
    firstDelay = 20.0,
    repeatDelayMin = 25.0,
    repeatDelayMax = 40.0,
    -- He counts as standing still below this speed (m/s, x and y), e.g. on a slow moving platform not.
    maxSpeed = 0.3,
    acts =
    {
        { clip = "LookSide", time = 3.5, line = "Booooring!" },
        { clip = "LookBack", time = 3.9, line = "Is somebody there? ... No? Okay." },
        { clip = "Wave", time = 1.1, line = "Hello? Is anybody still playing?" },
        { clip = "FightStance", time = 2.7, loop = true, line = "Come on, dinosaurs! I am ready! ... Hello?" },
        { clip = "Idle", time = 3.0, loop = true, line = "Wake me up when something happens." },
        { clip = "TurnLeft", time = 1.0, line = "I could count the leaves. One... two... boring." },
        { clip = "TurnRight", time = 1.0, line = "I bet the dinosaurs are having more fun than me." },
        { clip = "LookSide", time = 3.5, line = "Do I have to press the buttons myself now?" },
        { clip = "Idle", time = 2.0, loop = true, line = "Standing around is hard work, too." }
    }
};

---------------------------------------------------------------------------------------------------
-- Agathe's wheel riddles (Level40: "Raetsel 1"). Key: plain scene name. The logic lives in WheelPuzzle.lua (LuaScriptComponent on the box).
--   wheels:       game object NAMES of the wheels (category PointOfInterest, TagName WheelPuzzle, no physics). Their orientation in the
--                 scene is the solved one (the cut matches the picture on the box).
--   steps, stepAngle: positions per wheel and degrees per position. Position k = k * stepAngle clockwise (seen from the camera).
--   coupling:     turning wheel i by d (+1 = right = clockwise, -1 = left) turns every wheel j by d * coupling[i][j].
--   start:        the scrambled positions at the start and after the reset lever. Solved = all 0.
--                 Level40: start 1 0 3, shortest solution A+ B+ C+ C+ (A = left, B = middle, C = right).
--   useReachX:    'Use' on a wheel only works when Lax stands at most this far (x) from it.
--   turnTime:     seconds of one notch, resetTime: seconds of the reset (lever).
--   boxName:      the box with the picture, it carries the script and the SimpleSoundComponent squeakSoundName (SqueakyWheel.wav).
--   leverName:    the reset lever (TagName Lever, JointHingeActuatorComponent + SimpleSoundComponent lever1.wav).
--   chest, lid, item, glitterName: the treasure chest (TagName WheelChest), its lid (JointHingeActuatorComponent) and the item in it,
--                 all HideOnConnect true. The chest appears when solved, 'Use' opens it (lidOpenAngle at lidOpenRate).
--   solvedFlag, openedFlag: world flags (saved).
WHEEL_PUZZLES =
{
    Level40 =
    {
        wheels = { "WheelLeft", "WheelMid", "WheelRight" },
        steps = 6,
        stepAngle = 60,
        coupling =
        {
            { 1, -1, 0 },
            { 0, 1, 1 },
            { -1, 0, 1 }
        },
        start = { 1, 0, 3 },
        useReachX = 0.7,
        turnTime = 0.45,
        resetTime = 1.2,
        boxName = "Geometry_2",
        squeakSoundName = "Squeak",
        leverName = "Lever_0",
        chest = "WheelChest",
        lid = "WheelChestTop",
        item = "ShoesSlide",
        glitterName = "Glitter",
        lidOpenAngle = 90,
        lidOpenRate = 60,
        solvedFlag = "WheelPuzzle_Level40_Solved",
        openedFlag = "WheelPuzzle_Level40_Opened",
        turnHintFlag = "WheelPuzzle_Level40_TurnHint",
        -- The chest becomes solid (like the chest of Level10) once Lax stands at least this far (x) from it: it appears right where he
        -- stands at the middle wheel and must not push him away.
        chestSolidDistanceX = 1.0,
        lines =
        {
            notInFront = { "I have to stand right in front of a wheel." },
            -- Only the very first time (world flag turnHintFlag). No button names: the mapping is up to the player.
            turnHint = { "Let's see which way this thing turns." },
            solved = { "Done it! Neat." },
            alreadySolved = { "It fits. I am not touching that again." },
            chestOpen = { "A chest! Let us see what Agathe hid in there." },
            chestItemLeft = { "The shoes are still in there." },
            chestEmpty = { "Empty. I have what was in it." },
            leverReset = { "Back to the start. Once more from the beginning." },
            leverNothing = { "Nothing to turn back. Everything is at the start." },
            leverSolved = { "Everything fits already. Better leave it like that." }
        }
    },
};

-- The slide shoes (ShoesSlide from the wheel riddle of Level40, ABILITY_CAN_SLIDE): ducking on a slope Lax slides down (C++), and from
-- minSpeed (m/s along x) on he mows enemies down: dead at once, all energy gone, ragdoll. See SlideShoes.lua. Bosses and projectiles not.
--   frontReach / behindReach: how far in front of him (resp. already behind his middle) an enemy is hit, along x.
--   verticalReach, depthReach: the enemy must be on his height (y) and his walking line (z).
--   knockbackFactor: how hard the corpse flies away. enemyRefreshTime: seconds between two lookups of the enemies of the scene.
-- Debug: shows the collision hulls of all enemies of the scene (category Enemy, its PhysicsComponent: PhysicsActiveComponent
-- and every derivation, ragdoll, compound, ...). Switched in the connect of PrehistoricLax.lua (showEnemyCollisionHulls(true / false)),
-- switched back in its disconnect. Enemies spawned later (SpawnComponent) are not included. The ragdoll hulls need the engine fix of
-- PhysicsRagDollComponentV2::showDebugData (2026-12-10), before it only showed them after a state change.
EnemyHullDebug = EnemyHullDebug or { ids = {} };

function showEnemyCollisionHulls(show)
    hideEnemyCollisionHulls();
    if (true ~= show) then
        do return end;
    end
    local controller = AppStateManager:getGameObjectController();
    local enemies = controller:getGameObjectsFromCategory("Enemy");
    -- Attention: the table from C++ starts at index 0, pairs() does not care.
    for key, object in pairs(enemies) do
        local enemy = controller:castGameObject(object);
        local physicsComponent = enemy:getPhysicsComponent();
        if (nil ~= physicsComponent) then
            -- showDebugData toggles: remembered, so the disconnect switches exactly these back off.
            physicsComponent:showDebugData();
            EnemyHullDebug.ids[#EnemyHullDebug.ids + 1] = enemy:getId();
        end
    end
    log("[EnemyHullDebug] Collision hulls shown: " .. tostring(#EnemyHullDebug.ids));
end

function hideEnemyCollisionHulls()
    local controller = AppStateManager:getGameObjectController();
    for i = 1, #EnemyHullDebug.ids do
        local enemy = controller:getGameObjectFromId(EnemyHullDebug.ids[i]);
        if (nil ~= enemy and nil ~= enemy:getPhysicsComponent()) then
            enemy:getPhysicsComponent():showDebugData();
        end
    end
    EnemyHullDebug.ids = {};
end

SLIDE_SHOES =
{
    minSpeed = 6.0,
    frontReach = 1.2,
    behindReach = 0.3,
    verticalReach = 1.5,
    depthReach = 1.5,
    knockbackFactor = 1.5,
    enemyRefreshTime = 1.0
};

---------------------------------------------------------------------------------------------------
-- Luizius' day/night machine in Level39 (Level39/DarkMachine.lua on the machine, TagName DarkMachine, category PointOfInterest).
-- The first HeavyBrick that crumbles in the scene calls Luizius: he flies in, fixes the machine, the wheel turns, the world gets dark.
-- 'Use' at the machine (CLICK2POINT_INTERACTIONS.DarkMachine) brings the day back for ever.
-- Times of the AtmosphereComponent: "hh:mm". Distances are in its normalized time: 06:00 = 0, 12:00 = 0.5, 18:00 = 1 = -1, 24:00 = -0.5.
DARK_MACHINE =
{
    luiziusName = "Luizius",
    cameraName = "GameCamera",
    -- The invisible static wall in front of the way down to Level40, deleted once the light is back.
    wallName = "DarkWall",
    -- World flags (saved): darkened = Luizius was here, restored = light for ever, Luizius never comes again.
    darkenedFlag = "Level39_Darkened",
    restoredFlag = "Level39_LightRestored",
    -- In play everything lay in shadow (editor fine). The AtmosphereComponent turns the SunLight while the game runs: at 12:00
    -- the sun stood straight above (ceilings shadow every floor, walls facing the camera got no direct light). 08:21 = 35 degrees high, with
    -- sunAzimuth 135 (degrees, AtmosphereComponent:setAzimuth) the light direction is -1 -1 -1 like the SunLight in the editor.
    -- Steeper sun: later dayTime (09:00 = 45 degrees). The darken / lighten distances must be computed again then (sum 2.0).
    dayTime = "08:21",
    sunAzimuth = 135,
    nightTime = "00:30",
    -- 08:21 (0.196) -> 00:30 (-0.458) forwards (noon and dusk on the way) and 00:30 -> 08:21 forwards (dawn on the way).
    darkenDistance = 1.346,
    lightenDistance = 0.654,
    -- Seconds the wheel turns until it is dark / light again.
    darkenTime = 4.0,
    lightenTime = 4.0,
    -- Brightness of the parallax background at night (1 = day, see WorkspaceBackgroundComponent:setBackgroundBrightness).
    -- 0.25 was too dark (together with the HDR values in DarkMachine.lua VIEW).
    -- 0.4 together with the brighter HDR night was too bright.
    darkBackgroundBrightness = 0.3,
    -- Seconds Luizius fixes the machine (clip "fixing" 1.83 s, a little longer for the squeak) and laughs.
    fixingTime = 2.0,
    laughTime = 2.5,
    -- Near the invisible wall (x/y distance in m) Lax says one of the wallLines, at most every wallTalkCooldown seconds.
    wallTalkDistanceX = 3.0,
    wallTalkDistanceY = 3.0,
    wallTalkCooldown = 8.0,
    -- Clips of Mage1.mesh. A clip the mesh does not have is skipped (log).
    clipIdle = "idle-01",
    clipFixing = "fixing",
    clipLaugh = "joy-01",
    clipCast = "cast-01",
    darkLines =
    {
        "Hey! Who turned off the sun?",
        "That little wizard and his squeaky machine. I bet he can turn it back, too.",
        "Hmm... if HE can turn that wheel, so can I."
    },
    wallLines =
    {
        "Down there? In the dark? No, no, no.",
        "I cannot see my own feet. I am not going down there.",
        "Afraid of the dark? Me? ... A little."
    },
    -- 'Use' in the dark: Lax turns to the machine and says lightLine, lightPause seconds after it he starts to turn the wheel (WheelState).
    lightLine = "There will be light! Haha!",
    lightPause = 0.3,
    restoreStartLines = { "Come on, you squeaky thing. Turn!" },
    restoredLines =
    {
        "Ha! The sun is back!",
        "And this time it stays. Let that little wizard try again."
    },
    -- Luizius mocks Lax after the darkness (his SpeechBubbleComponent), then he laughs: sound "Laugh" with this file (Lax' own recording).
    luiziusLines = { "Hehehe! Lights out, caveboy! Let's see you find your way in the dark!" },
    laughSoundName = "Laugh.ogg",
    useDayLines = { "A strange machine with a big wheel. Better not touch it." },
    useRestoredLines = { "The wheel is stuck now. Good. It stays day." }
};

---------------------------------------------------------------------------------------------------
-- Toucans (Level6), Toucan.lua only reads these values. The TagName "Toucan" flies around its home spot, dive-bombs
-- the player when he comes below it and then hovers exhausted behind him. The "ToucanUp" only flies its waypoints.
---------------------------------------------------------------------------------------------------
TOUCAN =
{
    -- ── ToucanUp: flies its waypoints ───────────────────────────────────────────────
    -- The Node game objects "<name>_1", "<name>_2", ... in the order of the numbers, from the last back to the first.
    -- Without numbered ones between "<name>_Top" and "<name>_Bottom". Only if one of them is missing: this far above /
    -- below the start position.
    patrolUp = 7.0,
    patrolDown = 4.0,
    patrolSpeed = 4.0,
    -- It keeps its editor orientation and turns half around the up axis when the flight changes sides at a waypoint.
    -- Turn speed = remaining angle * patrolTurnStrength, at most patrolMaxTurnSpeed rad/s (12: a half turn in about 0.3 s).
    patrolTurnStrength = 14.0,
    patrolMaxTurnSpeed = 12.0,
    -- Every touch hurts (EnemyProfiles.ToucanUp hurtsOnTouch, like the acid frog): Toucan.lua sends the EnemyNearPlayerEvent as soon as the
    -- body of the player overlaps the toucan. Formerly only the contact of the physics hurt, and that only fired on a hard bump.
    -- touchHalfWidth / touchHalfHeight: half the size of the toucan around its position. The player: about 0.3 to each side, 1.4 high.
    touchHalfWidth = 0.5,
    touchHalfHeight = 0.5,
    playerHalfWidth = 0.3,
    playerHeight = 1.4,

    -- ── Wandering around the home spot (where it stands in the scene) ───────────────
    wanderRadiusX = 1.5,
    wanderRadiusY = 0.6,
    -- Attention: the speeds are no problem for the MaxSpeed of the physics component, Toucan.lua raises it to the
    -- fastest of them.
    wanderSpeed = 3.0,

    -- ── When it dives ───────────────────────────────────────────────────────────────
    -- The player must be at most detectRangeX to the side, at most detectRangeBelow below the toucan and at most
    -- detectRangeAbove above it.
    detectRangeX = 9.0,
    detectRangeBelow = 9.0,
    detectRangeAbove = 0.5,
    -- Stops in the air and screeches this long before it dives: the warning to get the timing right.
    windupTime = 0.4,
    -- After coming home from a dive: no new dive before this.
    diveCooldown = 1.5,

    -- ── The dive ────────────────────────────────────────────────────────────────────
    diveSpeed = 10.0,
    diveHeightOverPlayer = 0.7,    -- lowest point of the swoop, above the player's origin
    diveMinRadius = 2.5,           -- an arc even if the player stands right below it
    diveExitDistance = 3.5,        -- how far past the player it comes out
    diveArcPoints = 10,            -- waypoints of the arc, more = rounder

    -- ── Exhausted after the dive: the window to club it from behind ──────────────────
    exhaustedHeightOverPlayer = 1.3,
    exhaustedTime = 2.0,

    -- ── Reaction to a landed hit, then it flies home ─────────────────────────────────
    hitKnockbackHorizontal = 6.0,
    hitKnockbackUp = 3.0,
    hitStunTime = 0.5,

    goalRadius = 0.6,
    rotationSpeed = 10.0,
    -- A flight that takes longer counts as done (a waypoint inside a wall would hold it forever).
    maxFlightTime = 6.0,
    -- Gravity of the corpse, the living toucan flies with 0.
    deathGravityY = -16.9
};

---------------------------------------------------------------------------------------------------
-- Global game balancing. Everything static and global lives here, so it is encrypted together with
-- this file and can not be tampered with.
---------------------------------------------------------------------------------------------------

-- Player
PLAYER_NAME = "PrehistoricLax";       -- game object name of the player, the enemies look for it
PLAYER_IFRAME_TIME = 0.8;             -- invulnerability after an enemy hit, in seconds
PLAYER_IFRAME_BLINK_INTERVAL = 0.08;  -- blink rate of the player during the invulnerability
MAX_ENERGY_PLUS_AMOUNT = 20;          -- max energy a 'MaxEnergyPlus' item (life) adds for good
GOLD_SACK_COINS = 500;                -- coins a 'GoldSack' item (Level36, end of the secret tunnel) gives, see takeEnergyItem
-- Seconds until a taken energy item is deleted. Until then it is only hidden, so its SimpleSoundComponent can play to the end.
ITEM_SOUND_DELETE_DELAY = 3.0;
PLAYER_DEATH_KNOCKBACK_HORIZONTAL = 4.0; -- the dead player is thrown backwards with this velocity once ...
PLAYER_DEATH_KNOCKBACK_UP = 3.0;         -- ... and this upward velocity, then lies still
PLAYER_RAGDOLL_TIME = 5.0;            -- seconds in the ragdoll until the energy is refilled

-- Status bar: damage trail of the energy bar (EnergyTrailProgress under EnergyProgress).
HUD_ENERGY_TRAIL_DELAY = 0.3;         -- seconds the trail holds the old value after a hit
HUD_ENERGY_TRAIL_SPEED = 60;          -- then it shrinks with this many percent per second

-- Player progression. The attributes live on the main game object: Experience is the TOTAL experience of the run (it is not set
-- back to 0 at a level up, so the player sees how much he has collected altogether), Ascension the total experience at which the
-- next level is reached (getTotalExperienceForLevel).
--
-- Needed experience: ASCENSION_BASE * level ^ ASCENSION_EXPONENT (level 1: 20, 2: 61, 3: 116,
-- 5: 263, 10: 796). Polynomial instead of exponential (Diablo): with few enemies an exponential
-- curve becomes a wall after a handful of levels.
--
-- Replaying a stage is allowed, but outleveled enemies give less experience (like Diablo 2): up to
-- EXPERIENCE_PENALTY_GRACE levels above the enemy there is no penalty, every further level costs
-- EXPERIENCE_PENALTY_PER_LEVEL, but never below EXPERIENCE_MIN_FACTOR. Grinding the first stage
-- therefore stalls after a few levels, the next stage has to be played.
--
-- Stage level: the enemy types come back in later scenes with their old profile level (a rhino is level 1 in Level2 and in
-- Level27). Measured against that, the penalty would cut every kill to EXPERIENCE_MIN_FACTOR after a few levels and the player
-- could only level up with the lightning bolt. Therefore a kill counts at least with the level of the stage it happens in
-- (getStageLevel): the enemy level is raised to it and the experience grows with the ratio of the levels to the power of
-- STAGE_EXPERIENCE_EXPONENT (stage 13, rhino level 1 with 10 experience: 10 * 13 ^ 0.25 = 19). Old stages keep their low level, so
-- grinding them still stalls.
-- Formerly the experience grew by the full ratio (exponent 1): the cheap early enemies kept the rate of the first levels, where two
-- rhinos are a level. In Level33 (stage 13) a lion gave 70 * 13 / 3 = 303, a level up came every 3 to 4 enemies.
PLAYER_BASE_ENERGY = 100;             -- max energy at level 1
ENERGY_PER_LEVEL = 10;                -- max energy gained per level up
STRENGTH_PER_LEVEL = 2;               -- strength gained per level up (level 1 starts with the attribute's value)
ASCENSION_BASE = 20;

-- Only while testing in NOWA-Design (false == Core:isGame()): the player starts every test run with this energy and strength, so a
-- level can be tested without dying all the time. The max energy is at least EDITOR_TEST_ENERGY there, see getMaxEnergy.
EDITOR_TEST_ENERGY = 1000;
EDITOR_TEST_STRENGTH = 50;

ASCENSION_EXPONENT = 1.6;
EXPERIENCE_PENALTY_GRACE = 1;
EXPERIENCE_PENALTY_PER_LEVEL = 0.2;
EXPERIENCE_MIN_FACTOR = 0.1;
STAGE_LEVEL_PER_SCENE = 0.4;          -- stage level of "LevelN" = floor(N * this): Level11 4, Level20 8, Level27 10, Level29 11
-- How much the experience of an enemy below the stage level grows: (stageLevel / enemyLevel) ^ this. 1 = by the full ratio (too fast,
-- see above), 0 = not at all. With 0.25 a level needs about 20 to 30 enemies of the stage, when the player is at the stage level
-- (Level33, stage 13, 1212 experience for level 13: lion 101, frog 81, coyote 29, rhino 19). Enemies come back when a scene is
-- started again, so leveling must stay slow; above the stage level the penalty (EXPERIENCE_PENALTY_*) slows it down further.
STAGE_EXPERIENCE_EXPONENT = 0.25;
-- All experience of normal enemies (not bosses) times this (leveling is still too fast in general).
EXPERIENCE_GLOBAL_FACTOR = 0.6;
-- Grinding (Level30: kill the pterodactyl, save, it comes back, kill it again): per scene and enemy type the first kills
-- give the full experience, as many as there are of that type in the scene (counted at the first kill), at least REPEAT_KILL_FREE_MIN.
-- Every further kill of that type in that scene gives REPEAT_KILL_FACTOR times the one before, below REPEAT_KILL_MIN_FACTOR nothing.
-- The counters are world values (GameProgressModule), so they are part of the save game: saving and reloading does not reset them,
-- a new run does. Bosses are not affected.
REPEAT_KILL_FREE_MIN = 1;
REPEAT_KILL_FACTOR = 0.5;
REPEAT_KILL_MIN_FACTOR = 0.1;
-- Stage levels that do not follow the scene number, key: Core:getSceneName(). Secret scenes (LevelS1, LevelX1 ...) have no
-- number and stage level 0 unless they are listed here, so their enemies count with their profile level.
STAGE_LEVELS =
{
    -- Level24 = 12,
};

-- Level of the current stage for the experience of a kill, see the stage level above.
function getStageLevel()
    local sceneName = Core:getSceneName() or "";
    if (nil ~= STAGE_LEVELS[sceneName]) then
        return STAGE_LEVELS[sceneName];
    end
    local sceneNumber = tonumber(string.match(sceneName, "Level(%d+)$") or "");
    if (nil == sceneNumber) then
        return 0;
    end
    return math.floor(sceneNumber * STAGE_LEVEL_PER_SCENE);
end

-- Experience needed to get from 'level' to the next one.
function getRequiredExperience(level)
    return math.floor(ASCENSION_BASE * level ^ ASCENSION_EXPONENT + 0.5);
end

-- The total experience at which the player leaves 'level' (level 1: 20, 2: 81, 3: 197 ...). Level 0 gives 0, the start of level 1.
function getTotalExperienceForLevel(level)
    local total = 0;
    for currentLevel = 1, level do
        total = total + getRequiredExperience(currentLevel);
    end
    return total;
end

-- Save games made before the experience was counted in total hold only the experience within the level. Such a value is below the
-- total at which the level began, so the experience of the levels before is added. A total value is never below it.
function toTotalExperience(level, experience)
    local levelStart = getTotalExperienceForLevel(level - 1);
    if (experience < levelStart) then
        return levelStart + experience;
    end
    return experience;
end

-- The max energy the 'MaxEnergyPlus' items (life) added. A global value, so it is part of the save game; like everything
-- else of a run it is cleared by startNewRun.
MAX_ENERGY_BONUS_KEY = "MaxEnergyBonus";

function getMaxEnergyBonus()
    local globalValue = AppStateManager:getGameProgressModule():getGlobalValue(MAX_ENERGY_BONUS_KEY);
    if (nil == globalValue) then
        return 0;
    end
    return globalValue:getValueNumber();
end

function addMaxEnergyBonus(amount)
    AppStateManager:getGameProgressModule():setGlobalNumberValue(MAX_ENERGY_BONUS_KEY, getMaxEnergyBonus() + amount);
end

-- Max energy of the player at 'level', including what the life items added.
function getMaxEnergy(level)
    local maxEnergy = PLAYER_BASE_ENERGY + (level - 1) * ENERGY_PER_LEVEL + getMaxEnergyBonus();
    -- Testing in the editor: else setEnergy would clamp the test energy back to the max energy of the level. Not with a test loadout
    -- (EDITOR_TEST_LOADOUTS), it starts with the real values a player would have there.
    if (false == Core:isGame() and false == isEditorTestLoadoutActive() and maxEnergy < EDITOR_TEST_ENERGY) then
        maxEnergy = EDITOR_TEST_ENERGY;
    end
    return maxEnergy;
end

-- Experience the player at 'playerLevel' gets for killing an enemy with 'profile'. At least 1. Below the stage level the enemy
-- counts with the stage level and its experience grows by the same ratio, see getStageLevel. Not for end bosses: their experience
-- is set by hand for their fight (the sabertooth cats in Level28 would give 1000 * 11 / 7 each).
function getExperienceForKill(profile, playerLevel)
    local enemyLevel = profile.level;
    local baseExperience = profile.experience;
    if (true ~= profile.isBoss and nil == profile.bossGroup) then
        baseExperience = baseExperience * EXPERIENCE_GLOBAL_FACTOR;
    end
    local stageLevel = getStageLevel();
    if (true ~= profile.isBoss and stageLevel > enemyLevel and enemyLevel > 0) then
        baseExperience = baseExperience * (stageLevel / enemyLevel) ^ STAGE_EXPERIENCE_EXPONENT;
        enemyLevel = stageLevel;
    end

    local factor = 1 - EXPERIENCE_PENALTY_PER_LEVEL * (playerLevel - enemyLevel - EXPERIENCE_PENALTY_GRACE);
    if (factor > 1) then
        factor = 1;
    elseif (factor < EXPERIENCE_MIN_FACTOR) then
        factor = EXPERIENCE_MIN_FACTOR;
    end

    local experience = math.floor(baseExperience * factor + 0.5);
    if (experience < 1) then
        experience = 1;
    end
    return experience;
end

-- Weapons
CUDGEL_DAMAGE_FACTOR = 1.0;           -- cudgel damage per hit = player's Strength * this factor

-- The playable piano (organ), see PlayerPiano.lua and PianoState in PrehistoricLax.lua. It stands in Level27 next to the shack (it was in
-- Level13 before): only the scene objects move, nothing here depends on the scene.
-- The riddle: a note says "Feed the organ" -> the melody F E E D. It unlocks the wooden door of the shack (doorName), behind it sits the
-- golden Buddha (MONK).
--   bodyName:   the piano body (category PointOfInterest, TagName Piano). The keys are placed relative to it in connect.
--   keys:       left to right. name = game object, note = what counts for the solution, offset = the pivot of the key (back top
--               edge) in the frame of the body, unscaled. Each key has a SimpleSoundComponent (Piano_<note>4.wav) and a
--               DatablockPbsComponent (the glow of the selected key).
--   pressAngle: degrees the key tilts down. pressTime / releaseTime: seconds down / springing back.
--   tapMinY / tapMaxY: a tap (mouse, touch) between these heights (frame of the body) hits a key, anything else leaves the piano.
PIANO =
{
    bodyName = "PianoBody",
    keys =
    {
        { name = "PianoKey_C",  note = "C",  offset = Vector3(-0.48, 0.90, -0.15) },
        { name = "PianoKey_Cs", note = "Cs", offset = Vector3(-0.40, 0.90, -0.15), black = true },
        { name = "PianoKey_D",  note = "D",  offset = Vector3(-0.32, 0.90, -0.15) },
        { name = "PianoKey_Ds", note = "Ds", offset = Vector3(-0.24, 0.90, -0.15), black = true },
        { name = "PianoKey_E",  note = "E",  offset = Vector3(-0.16, 0.90, -0.15) },
        { name = "PianoKey_F",  note = "F",  offset = Vector3( 0.00, 0.90, -0.15) },
        { name = "PianoKey_Fs", note = "Fs", offset = Vector3( 0.08, 0.90, -0.15), black = true },
        { name = "PianoKey_G",  note = "G",  offset = Vector3( 0.16, 0.90, -0.15) },
        { name = "PianoKey_Gs", note = "Gs", offset = Vector3( 0.24, 0.90, -0.15), black = true },
        { name = "PianoKey_A",  note = "A",  offset = Vector3( 0.32, 0.90, -0.15) },
        { name = "PianoKey_As", note = "As", offset = Vector3( 0.40, 0.90, -0.15), black = true },
        { name = "PianoKey_B",  note = "B",  offset = Vector3( 0.48, 0.90, -0.15) },
    },
    whiteKeyWidth = 0.16,
    blackKeyWidth = 0.09,
    whiteKeyLength = 0.58,
    pressAngle = 4,
    pressTime = 0.12,
    releaseTime = 0.12,
    tapMinY = 0.70,
    tapMaxY = 1.25,
    -- The selected key glows (emissive of its DatablockPbsComponent).
    -- The selected key: tinted gold and glowing. Only the glow was hardly visible on the white keys.
    selectedEmissive = Vector3(1.6, 1.1, 0.2),
    selectedDiffuse = Vector3(1.0, 0.7, 0.15),
    solution = { "F", "E", "E", "D" },
    solvedFlag = "Piano_Solved",
    -- The wooden door of the shack (Level27), unlocked by F E E D. In the scene its JointHingeComponent has the limits 0..0 (locked),
    -- unlocked it may swing doorAngle degrees to both sides and gets a kick of doorKick rad/s around its pin (y). It stays unlocked:
    -- entering the scene again unlocks it at once, see openShackDoor in PrehistoricLax.lua.
    doorName = "shack4_door_0",
    doorAngle = 55,
    doorKick = 1.5,
    -- 2026-11-23: at +-doorAngle the door stayed half closed and Lax got stuck in the entrance. Unlocked it now swings fully open and
    -- stays there: the hinge limits become doorOpenAngle - doorOpenPlay .. doorOpenAngle (degrees, positive = into the shack, the side
    -- of doorKick). More than 90: the hinge sits 0.43 behind the walking plane (z -7.43), at 90 the open door would still touch Lax.
    -- A negative doorOpenAngle opens it outwards (towards the piano).
    doorOpenAngle = 115,
    doorOpenPlay = 8,
    -- The SimpleSoundComponent of the door that clicks when F E E D unlocks it (lever1.wav, like the yellow / red key doors).
    doorSoundName = "Unlock",
    -- The sheet music: without it the piano stays silent. SheetMusicItem used on the piano (CLICK2POINT_USE_ITEM.Piano) sets
    -- sheetFlag and shows sheetName (on the music rest, HideOnConnect). The sheet lies in the secret level LevelS1 (behind Level3).
    -- Attention: renaming sheetFlag after a release loses the state of the save games.
    -- Second melody, the easter egg of Level12 (Emma sings "tralla lala", 'Look' at her: Lax would love to play "Alle meine Entchen"
    -- on a piano). The first line of the song: C D E F G G A A A A G. Played once, the lightning bolt itemName (TagName LevelUp,
    -- HideOnConnect, in front of the piano at z -7) appears and the body plays its SimpleSoundComponent "Flash" (flash1.wav). Taken
    -- with 'Take' it gives the level up like every bolt. Nothing to do with the FEED riddle.
    ducklings =
    {
        notes = { "C", "D", "E", "F", "G", "G", "A", "A", "A", "A", "G" },
        flag = "Piano_Ducklings",
        itemName = "PianoBolt",
        lines = { "All my little ducklings... swimming on the lake!", "Huh? Something is crackling down there in front of the organ." },
        againLine = "I know that one by heart now."
    },
    sheetFlag = "Piano_SheetPlaced",
    sheetName = "PianoSheet",
    noSheetLines = { "I do not know how to get it going.", "I am missing the notes. Some sheet music would help." },
    sheetPlacedLines = { "The sheet music fits right onto the stand.", "Now the organ is ready. Let's make some music!" },
    solvedLines = { "F... E... E... D. FEED!", "Click! Something unlocked in the shack next door. The organ liked that." },
    solvedAgainLine = "It is fed already. Any more and it bursts.",
    -- Said by the player when he starts playing.
    hint = "Left, right: key. A: play. B or Select: enough music."
};

-- Agathe in Level27 (Level27/AgatheLevel27.lua), next to the piano, instead of the stone plate. Before she explains the piano riddle (PIANO), she
-- flattens the rhino that patrols left of her (rhinoName) with her pike: she waits at the end of its path nearest to her (waitWaypointName),
-- strikeReach towards her home, until it comes within strikeReach + strikeTolerance. Comes it not within waitTimeout seconds, she walks to it.
-- One blow: hitTime seconds into the attack clip, the whole strike takes strikeDuration. The rhino stays dead (rhinoDeadFlag).
--   *Clips: clip names tried in this order, exact names first, then names containing them (the log lists the clips of the mesh).
--   Attention: renaming rhinoDeadFlag after a release loses the state of the save games.
AGATHE_LEVEL27 =
{
    rhinoName = "Rhino_0",
    waitWaypointName = "Rhino_0_B",
    rhinoDeadFlag = "Level27_RhinoDead",
    walkSpeed = 3.0,
    arriveDistance = 0.15,
    strikeReach = 1.2,
    strikeTolerance = 0.3,
    strikeReachVertical = 1.5,
    waitTimeout = 8.0,
    hitTime = 0.45,
    strikeDuration = 1.2,
    knockbackFactor = 1.3,
    turnStrength = 10.0,
    -- She turns to the player within this distance (x) and height (y), a bit of her own direction keeps her half towards the viewer.
    turnDistance = 7.0,
    turnHeight = 2.5,
    keepFacingViewer = 0.35,
    blendTime = 0.2,
    idleClips = { "Girl 2 Idle", "Idle" },
    walkClips = { "Girl 2 Walk", "Walk" },
    attackClips = { "Girl 2 Punch", "Girl 2 Heavy Kick", "Punch", "Attack", "Slash", "Swing", "Kick" },
    waveClips = { "Girl 2 Wave", "Wave" },

    -- First talk, the rhino lives.
    busyLines =
    {
        "Wait a moment, Lax! Not now.",
        "First I have to flatten that stupid rhino over there. He has been trotting back and forth in front of my nose all day.",
        "Back and forth. Back and forth. Like a pendulum with bad breath.",
        "Hold my... no, I need my pike myself. Just wait here."
    },
    -- Talked to during the hunt.
    notNowLines = { "Psst! I am hunting. Rhinos see badly, but they hear very well." },
    strikeLine = "This one is for the bad breath!",
    -- Back from the hunt, she talks on by herself.
    afterHuntLines =
    {
        "So. Done. He will not trot anywhere anymore.",
        "Where were we? Ah yes. You look like someone who likes riddles. I LOVE riddles."
    },
    -- The player killed the rhino before she even asked.
    thanksLines =
    {
        "Lax! Did you flatten that annoying rhino? Thank you!",
        "He really got on my nerves. Back and forth all day long, snorting like a broken flute.",
        "I owe you one. And because I like you: a riddle!"
    },
    -- The player killed the rhino during her hunt: at once, and the rest at home.
    stolenCryLines = { "Hey! That was MY rhino!" },
    stolenLines =
    {
        "Well... thank you anyway. He got on my nerves.",
        "But next time I get the last blow. As a reward: a riddle. I love riddles."
    },
    -- A later visit, the rhino is gone.
    againLines = { "Lax! Without that rhino it is so peaceful here. Almost boring. Want a riddle?" },
    -- The piano riddle (play F E E D). The German translation keeps the English words, see German.txt.
    pianoLines =
    {
        "See the old piano over there? Someone left a note on it: 'Feed the organ.'",
        "Does that ring a bell? Scooby-Doo! The old episode with the creepy organ in the haunted mansion. 'A Night of Fright Is No Delight'.",
        "The white key on the far left is the C. The rest you can count yourself, you are a clever caveman."
    },
    -- Only while the sheet music is not on the piano yet (PIANO.sheetFlag). It lies in the secret level LevelS1 behind Level3.
    sheetLines =
    {
        "But without sheet music that piano does nothing. It is a very proud piano.",
        "I heard the notes are hidden in one of the first levels. In a secret place, behind a wall that sounds a bit hollow. Like the head of that rhino."
    },
    shackLines = { "And who knows what the shack next door hides, once the organ is full..." },
    -- The riddle is solved already (PIANO.solvedFlag).
    pianoSolvedLines =
    {
        "And you fed the organ already! F-E-E-D. Shaggy and Scooby would be proud.",
        "Next time I give you a harder riddle. Much harder."
    },
    -- The answer of the player after the riddle.
    playerAnswer = "Feed the organ... Now I am hungry myself. Anyone got Scooby Snacks?",
    playerAnswerSolved = "Scooby-Dooby-Doo!"
};

-- Agathe in Level36 (Level36/AgatheLevel36.lua), in front of the wall with the upper HeavyBrick. She waves when Lax comes near and has two riddles:
--   1. first talk: small talk (Valentine's Day, nobody brought her flowers), then the riddle of the diving goggles (secret level LevelS2 behind the
--      waterfall of Level24, where the ride slider takes Lax through the water).
--      After the first talk Lax says forgotLine to himself (he forgot Valentine's Day).
--   2. only after Lax gave her flowers (FlowerItem picked in the inventory, then 'Use' in front of her, CLICK2POINT_USE_ITEM.Agathe, action
--      giveAgatheFlowers): Lax says giveLine, then the exchange of getAgatheLevel36ThanksDialog (AgatheLevel36.lua runs it: she thanks him,
--      he asks for a Valentine's present, she has a riddle) and the riddle of the secret way under the world of Level36 (the well
--      without thorns, x113). Broken off (B), the next 'Talk' tells it in one go (phase "thanks").
-- The flowers (plant.03.mesh, game object "Flowers") lie in Level37. She takes them only in sceneName, anywhere else Lax keeps them
-- (wrongPlaceSpeech).
--   Attention: renaming the flags after a release loses the state of the save games.
AGATHE_LEVEL36 =
{
    sceneName = "Level36",
    riddle1Flag = "Level36_AgatheRiddle1",
    flowersFlag = "Level36_AgatheFlowers",
    riddle2Flag = "Level36_AgatheRiddle2",
    flowerResource = "FlowerItem",
    -- She turns to the player within this distance (x) and height (y), a bit of her own direction keeps her half towards the viewer.
    turnDistance = 7.0,
    turnHeight = 2.5,
    turnSpeed = 6.0,
    keepFacingViewer = 0.35,
    -- He has to go this much further away before she waves again when he comes back.
    waveRearmDistance = 3.0,
    blendTime = 0.2,
    idleAnimation = "Girl 2 Idle",
    waveAnimation = "Girl 2 Wave",

    -- First talk
    smallTalkLines =
    {
        -- First the praise for the brachio fight of Level35, then a change of topic to Valentine's Day (no "There you are"
        -- anymore, it did not fit after she watched the fight).
        "Hi Lax, awesome fight! You really punched those brachios right in the snout!",
        "It was really fun to watch!",
        "Something else: do you know what day it is today? Valentine's Day!",
        "And nobody brought me flowers. Not a single one. Not even a dandelion.",
        "Well. Maybe someone still will. Someone who climbs through every canyon anyway..."
    },
    riddle1Lines =
    {
        "Oh, by the way, I have a riddle for you.",
        "To keep up with the fish, walk to the level where someone takes you along through a waterfall.",
        "There is a secret level there."
    },
    -- Later talks, still no flowers
    againLines = { "Still no flowers? Valentine's Day is not over yet, Lax." },
    riddle1AgainLines =
    {
        "My riddle again? To keep up with the fish, walk to the level where someone takes you along through a waterfall.",
        "There is a secret level there."
    },
    -- Lax says it to himself after the first talk
    forgotLine = "Ah, what an idiot I am! Valentine's Day... I totally forgot about it.",
    -- Lax gave her the flowers: the exchange, see getAgatheLevel36ThanksDialog
    giveLine = "Here you go, flowers for you!",
    thanksLines = { "Ohhh, flowers! For me? Thank you, Lax! That makes me really happy." },
    presentQuestion = "Do I get something for Valentine's Day too??",
    presentLines = { "Yesss! A riddle!" },
    presentSigh = "Oh no, not again.",
    promiseLines = { "Don't worry, nothing difficult. And if you solve it, you will be rich!" },
    -- The well without thorns (x113) is the 15th canyon of Level36, counted from the left (closed the gap at x111 between the
    -- pillars, before it was the 16th). Count again when the level changes.
    -- A sum that gives 15 (root of 225), "root" twice: the square root and the root (the bottom) of the canyon.
    riddle2Lines =
    {
        "Do not count 225 canyons. Find their root instead, from the left, each one, even the narrowest.",
        "At the root of the canyon you are looking for, no thorns grow. And its floor is only a dream."
    },
    -- Later talks after the flowers
    flowersAgainLines = { "My flowers are still blooming, Lax. You know what? You are a real gentleman." },
    riddle2AgainLines =
    {
        "My riddle again? Do not count 225 canyons. Find their root instead, from the left, each one, even the narrowest.",
        "At the root of the canyon you are looking for, no thorns grow. And its floor is only a dream."
    },
    -- The answer of the player at the end
    playerAnswer1 = "Keep up with the fish? Sounds wet. And a little like a hint.",
    playerAnswer2 = "Oh dear, can I still do sums in my head? These days everything is done with a calculator and AI...",
    -- Flowers for Agathe anywhere else
    wrongPlaceSpeech = "Flowers for Agathe? Better on a special day. I keep them for now."
};

-- Which talk Agathe of Level36 has now: "first", "riddle1Again", "thanks" (flowers just given) or "riddle2Again".
function getAgatheLevel36Phase()
    local c = AGATHE_LEVEL36;
    if (true == isWorldFlagSet(c.flowersFlag)) then
        if (true == isWorldFlagSet(c.riddle2Flag)) then
            return "riddle2Again";
        end
        return "thanks";
    end
    if (true == isWorldFlagSet(c.riddle1Flag)) then
        return "riddle1Again";
    end
    return "first";
end

-- The lines and the answer of the player of a phase (getAgatheLevel36Phase).
function getAgatheLevel36Lines(phase)
    local c = AGATHE_LEVEL36;
    local lines = {};
    local function add(from)
        for i = 1, #from do
            lines[#lines + 1] = from[i];
        end
    end
    if ("first" == phase) then
        add(c.smallTalkLines);
        add(c.riddle1Lines);
        return lines, c.playerAnswer1;
    elseif ("riddle1Again" == phase) then
        add(c.againLines);
        add(c.riddle1AgainLines);
        return lines, c.playerAnswer1;
    elseif ("thanks" == phase) then
        add(c.thanksLines);
        add(c.promiseLines);
        add(c.riddle2Lines);
        return lines, c.playerAnswer2;
    end
    add(c.flowersAgainLines);
    add(c.riddle2AgainLines);
    -- The flowers came before the first talk: the riddle of the goggles is still owed.
    if (false == isWorldFlagSet(c.riddle1Flag)) then
        add(c.riddle1Lines);
    end
    return lines, c.playerAnswer2;
end

-- The exchange after Lax gave her the flowers (his giveLine comes before, from giveAgatheFlowers in PrehistoricLax.lua). Steps in order:
-- who = "Agathe" (her bubble) or "Lax" (his bubble), lines = the captions. AgatheLevel36.lua runs it.
function getAgatheLevel36ThanksDialog()
    local c = AGATHE_LEVEL36;
    local last = {};
    for i = 1, #c.promiseLines do
        last[#last + 1] = c.promiseLines[i];
    end
    for i = 1, #c.riddle2Lines do
        last[#last + 1] = c.riddle2Lines[i];
    end
    return
    {
        { who = "Agathe", lines = c.thanksLines },
        { who = "Lax", lines = { c.presentQuestion } },
        { who = "Agathe", lines = c.presentLines },
        { who = "Lax", lines = { c.presentSigh } },
        { who = "Agathe", lines = last },
        { who = "Lax", lines = { c.playerAnswer2 } }
    };
end

-- Emma in the village of Level38 in front of her shop (Level38/EmmaLevel38.lua). After her lines the shop opens (SHOP_EMMA, PlayerShop.lua).
EMMA_LEVEL38 =
{
    greetedFlag = "Level38_EmmaGreeted",
    -- She turns to the player within this distance (x) and height (y), a bit of her own direction keeps her half towards the viewer.
    turnDistance = 7.0,
    turnHeight = 2.5,
    turnSpeed = 6.0,
    keepFacingViewer = 0.35,
    waveRearmDistance = 3.0,
    blendTime = 0.2,
    -- Fallback, if her mesh has no clip with "Idle" in its name. Otherwise she plays all of them at random one after the other.
    idleAnimation = "Girl 1 Idle",
    waveAnimation = "Girl 1 Wave",

    firstLines =
    {
        "Lax! You made it all the way up here? Through the whole water maze?",
        "Welcome to our little village above the canyon. And look: I opened a shop!",
        "Coins for things, things for coins. Have a look at my shelf!"
    },
    againLines = { "Back again, Lax? What can I get you?" },
    playerAnswer1 = "A shop! Finally something to spend my coins on.",
    playerAnswer2 = "Let me have a look."
};

-- Which talk Emma of Level38 has now: "first" or "again".
function getEmmaLevel38Phase()
    if (true == isWorldFlagSet(EMMA_LEVEL38.greetedFlag)) then
        return "again";
    end
    return "first";
end

-- The lines and the answer of the player of a phase (getEmmaLevel38Phase).
function getEmmaLevel38Lines(phase)
    local c = EMMA_LEVEL38;
    if ("first" == phase) then
        return c.firstLines, c.playerAnswer1;
    end
    return c.againLines, c.playerAnswer2;
end

-- Sets the captions of an NPC bubble, one per line. The 'Talk' verb shows them (startNpcTalk restarts the sequence).
function setNpcLines(speechBubble, lines)
    if (nil == speechBubble) then
        do return end;
    end
    speechBubble:setCaptionCount(#lines);
    for i = 1, #lines do
        -- Attention: the captions of the component start at index 0.
        speechBubble:setCaptionAt(i - 1, lines[i]);
        speechBubble:setSpeechDurationAt(i - 1, speechDurationFor(lines[i]));
    end
end

-- The pyramid with the sun wheel and the laser, see PyramidPuzzle.lua and DialState in PrehistoricLax.lua. Key: the scene name, so the
-- pyramid moves with its scene objects (LevelX1 for now, renamed later: only this key and flagPrefix change).
--   flagPrefix:     the world flags <flagPrefix>_CrystalPlaced / _DiskPlaced / _DialSolved / _LaserFired. Attention: renaming it after a
--                   release loses the state of the save games.
--   crystalName:    the crystal on the podest (HideOnConnect), shown with CrystalOrbItem used on the podest (TagName CrystalPodest).
--   diskName:       the sun wheel (PhysicsActive + JointHingeActuator, HideOnConnect, limits 0..0 in the scene), shown with GearItem used
--                   on the socket (TagName DiskSocket). SimpleSoundComponents "Click" (each notch) and "Grind" (spinning).
--   notchDegrees:   one press left / right turns it this far. turnSign: -1 flips the turning direction, if it looks the wrong way.
--   solution:       the digits, + = right, - = left: PI 3.14159 = 3 right, 1 left, 4 right, 1 left, 5 right, 9 left.
--   solvedAngle:    where the wheel stands when solved: the sum of the solution times notchDegrees (1 * 36) plus a quarter turn.
--   roofPieces:     the JointSliderActuators of the roof (TargetPosition 0 in the scene) and their open targets.
--   plugNames:      the rock plugs over the shaft (PhysicsCrumbleComponent, Energy 9999 so the cudgel cannot open them).
--   beam*:          standing in the beam (x, from beamMinY to beamMaxY) costs beamHit.
--   *Impact:        camera shake (followCamera2DComponent:impact, 0..1).
PYRAMID_PUZZLES =
{
    LevelX1 =
    {
        flagPrefix = "Pyramid_LevelX1",
        crystalName = "Diamond1_0",
        crystalGlitterName = "CrystalGlitter",
        diskName = "Disk_35_0",
        notchDegrees = 36,
        turnSign = 1,
        maxDiskAngle = 720,
        turnRate = 240,
        resetRate = 540,
        finalTurnRate = 60,
        diskRestoreRate = 3600,
        solution = { 3, -1, 4, -1, 5, -9 },
        solvedAngle = 126,
        roofPieces =
        {
            { name = "StoneRoofBlockSmall_01_179_0", target = 2 },
            { name = "StoneRoofBlockSmall_01_179_2", target = 2 },
            { name = "StoneRoofBlockSmall_01_179_1", target = -2 },
            { name = "StoneRoofBlockSmall_01_179_3", target = -2 }
        },
        roofRate = 1.2,
        roofRestoreRate = 20,
        roofOpenTime = 2.0,
        roofSoundObject = "StoneRoofBlockSmall_01_179_0",
        roofSoundName = "Drag",
        -- The cannon carries the sounds "Beam" (loop), "Fire" and "Crumble".
        cannonName = "LaserCannon",
        laserFeedName = "LaserFeed",
        laserBeamName = "LaserBeam",
        laserGlowName = "LaserGlow",
        streaksName = "LaserStreaks",
        impactName = "LaserImpact",
        impactFireName = "LaserImpactFire",
        plugNames = { "LaserPlug_0", "LaserPlug_1", "LaserPlug_2" },
        -- Seconds: the crystal feeds the cannon, the beam burns, the beam fades after the rock crumbled.
        chargeTime = 1.5,
        burnTime = 2.5,
        fadeTime = 0.6,
        beamX = 46.38,
        beamHalfWidth = 0.6,
        beamMinY = 12.3,
        beamMaxY = 19.5,
        beamHit = { strength = 30, playerKnockbackHorizontal = 8.0, playerKnockbackUp = 5.0, playerKnockbackTime = 0.3 },
        roofImpact = 0.25,
        fireImpact = 0.35,
        crumbleImpact = 0.6,
        lines =
        {
            podestEmpty = "A stone podest with a hollow on top. Something round and shiny belongs in there.",
            podestDone = "The crystal sits in place and hums softly.",
            crystalPlaced = "It fits! The crystal starts to glow.",
            socketEmpty = "A round hollow in the wall. A big coin would fit in there.",
            diskPlaced = "Click. The coin sits in the wall like a sun wheel.",
            dialDone = "The wheel does not move any more. It did its job.",
            dialHint = "Left, right: turn the wheel. A: press the stone. B: let go.",
            dialSolved = { "Three... one... four... one... five... nine. Pi!", "Something is grinding up there. The roof is moving!" },
            dialWrong = { "Grrrk. The wheel spins back. Wrong number.", "Nothing. Back to the start.", "The wheel does not like that number." },
            charge = "The crystal glows brighter... and brighter...",
            laserDone = { "Whoa! It burned a hole right through the rock!", "That is my way up." }
        }
    },
    -- TODO (Content): a further pyramid in another scene: copy the entry above with the names of that scene.
};

-- Lava: a water object (Water.lua, WaterVolume, WaterSurface2D in red) with the TagName LAVA_TAG_NAME. Without the fire talisman
-- (ABILITY_FIRE_TALISMAN) touching it costs LAVA_HIT and throws the player up, see updateLavaContact in PrehistoricLax.lua.
-- LAVA_CONTACT_DEPTH: the feet have to be this far below the surface, so walking along the rim does not burn.
LAVA_TAG_NAME = "Lava";
LAVA_HIT = { strength = 20, playerKnockbackHorizontal = 3.0, playerKnockbackUp = 14.0, playerKnockbackTime = 0.45 };
LAVA_CONTACT_DEPTH = 0.15;
LAVA_FIRST_LINE = "Hot! Hot! HOT! I need something against this heat.";

-- Under water: water objects (WaterVolumeComponent, not the lava, not a waterfall with 'Flow Speed' > 0) take the air, as soon as the head
-- (the player position + headHeight) is below the surface. The bar top left (OxygenWindow, OxygenProgress in global.scene) shows it, after
-- airTime seconds Lax drowns. With the diving goggles on (DivingGogglesItem used on himself, see CLICK2POINT_USE_ON_SELF) no air is taken
-- and no bar is shown. The goggles come off at every scene change. See updateDiving in PrehistoricLax.lua.
--   airTime:        seconds of air
--   headHeight:     height of the head above the player position (the feet)
--   refillTime:     seconds until the air is full again above the water, the bar hides then
--   warnTime:       Lax warns once per dive when only this much air is left
--   gogglesName:    the game object in global.scene that sits on the head (TagPointComponent DivingGogglesOnHead of the player)
DIVING =
{
    airTime = 45.0,
    headHeight = 1.1,
    refillTime = 3.0,
    warnTime = 10.0,
    gogglesName = "DivingGogglesWorn",
    gogglesOnLines =
    {
        "Goggles on! Now I am a fish. A fish with a great hairstyle.",
        "Goggles on. Blub. I mean: ready to dive!"
    },
    gogglesOffLines =
    {
        "Goggles off. The world is dry and blurry again. Well, just dry.",
        "Goggles off. My nose was already falling asleep."
    },
    lowAirLines =
    {
        "Blub! Air! I need air!",
        "Blub blub... running out of air!"
    }
};

-- Carrying and throwing objects (category Object, e.g. the crates Case3_*), unlocked by the crate from the treasure chest of
-- Level10 (ABILITY_CARRY). 'Use' in front of an object lifts it into the left hand (TagPointComponent CARRY.tagPointName on the
-- player), the player walks and jumps as always. The action key throws it forward, holding up while pressing it throws in a high
-- arc (flying enemies). 'Use' with nothing to use puts it down again. A hit (knockback, ragdoll) or a portal drops it.
-- The thrown object damages the first enemies it flies through: Strength * CUDGEL_DAMAGE_FACTOR * damageFactor, see WeaponStick.lua.
CARRY =
{
    tagPointName = "CarryInHand",
    -- Where the object hangs, in the local space of the hand bone ("Boy 1 L Hand"). Set on the tag point before every lift, so it
    -- can be tuned here. Tip: copy the values of a 'Bake Offset' of the TagPointComponent into here.
    offsetPosition = Vector3(0.25, 0.1, -0.45),
    offsetOrientation = Vector3(0, 0, 0),
    -- Lifting: at most this gap (m) between the side of the player and the side of the object, see getPointOfInterestDistance.
    pickupReach = 0.3,
    -- No throw right after lifting, the first press would otherwise come from the same button mash.
    minCarryTime = 0.3,
    -- Seconds from the press until the object leaves the hand, so it flies when the arm is forward (the punch is the throw animation).
    releaseDelay = 0.2,
    -- Normal throw: horizontal speed and the height of the arc (m). The vertical speed is computed from the gravity of the
    -- object, so a crate with gravity -29.9 flies the same arc as one with -16.9.
    throwSpeed = 10.0,
    throwHeight = 0.6,
    -- High throw (up held): less forward, much higher.
    highThrowSpeed = 4.0,
    highThrowHeight = 4.0,
    -- Part of the player's own horizontal speed that is added, a throw while running flies further.
    carrySpeedFactor = 0.5,
    -- Putting it down with 'Use': a tiny push forward.
    putDownSpeed = 1.0,
    -- Gap between the player and the object, when it leaves the hand (it is moved out of the player's capsule).
    releaseGap = 0.1,
    -- Damage and knockback of a hit, times the cudgel damage.
    damageFactor = 1.5,
    knockbackFactor = 1.3,
    -- How much the object bounces off a hit enemy: share of the speed back, and up.
    bounceBack = 0.3,
    bounceUp = 3.0,
    -- How close object and enemy must come, as a share of their half sizes added up. Above 1, because the bodies collide and
    -- only touch, their boxes never overlap.
    hitSlack = 1.1,
    -- The flight is over after this time, or when the object has become slow (after minFlightTime).
    maxFlightTime = 3.0,
    minFlightTime = 0.4,
    restSpeed = 0.8,
    -- Wear: after this many throws the object breaks when it lands (crates, pumpkins ...), see PlayerCarry.lua. 0 = never.
    -- It comes back with the next visit of the level, so a crate a puzzle needs (climbing up somewhere) can never be lost for good.
    maxUses = 5,
    -- SimpleSoundComponent of the player that plays when it breaks (Name "Break", SoundName break.wav).
    breakSoundName = "Break",
    noAbilitySpeech = "Way too heavy to lift. Pushing it around is all I can do with it.",
    handsFullSpeech = "My hands are full already.",
};

-- Rolling stone trap (Level9). A stone is a game object with Category Danger and TagName Stone (ProceduralGeometry Geoid).
-- A step with Category Trap and TagName DangerStep releases it: its game object ReferenceId is the Id of the platform
-- (TagName TiltPlatform) that carries the stone. That platform hangs on an ACTIVE JointHingeComponent with limits 0..0,
-- so it can not move. The step opens the limits (TILT_PLATFORM_ANGLE), the platform tilts and the stone rolls off.
-- A rolling stone kills everything it hits at once: the player goes into the ragdoll, enemies die (bosses excepted).
-- Lying still it is just a rock: it only kills when it moves TOWARDS its victim faster than STONE_KILL_MIN_SPEED. Running
-- into a lying (or slowly rocking) stone, or pushing it, is harmless: then the stone does not move towards the player.
STONE_TAG_NAME = "Stone";
DANGER_STEP_TAG_NAME = "DangerStep";
STONE_KILL_MIN_SPEED = 2.0;           -- m/s, speed of the stone towards its victim
TILT_PLATFORM_ANGLE = 90;             -- degrees the released platform may tilt to both sides
TILT_PLATFORM_KICK = 1.0;             -- rad/s, wakes the sleeping platform and tips it over (left side down)

-- Whether the given game object is a stone of the trap that rolls towards the victim fast enough to kill.
-- Attention: formerly the plain speed of the stone. The player running into the lying stone already counted then (the stone
-- rocks a little, the push of the player moves it). Now only the part of the stone's velocity pointing at the victim counts.
-- Without a victim the plain speed.
function isDeadlyStone(gameObject, victimGameObject)
    if (nil == gameObject or gameObject:getTagName() ~= STONE_TAG_NAME) then
        return false;
    end
    local physicsActiveComponent = gameObject:getPhysicsActiveComponent();
    if (nil == physicsActiveComponent) then
        return false;
    end
    local velocity = physicsActiveComponent:getVelocity();
    if (nil == victimGameObject) then
        return velocity:length() >= STONE_KILL_MIN_SPEED;
    end
    local towardsVictim = victimGameObject:getPosition() - physicsActiveComponent:getPosition();
    if (towardsVictim:length() < 0.001) then
        return velocity:length() >= STONE_KILL_MIN_SPEED;
    end
    return velocity:dotProduct(towardsVictim:normalisedCopy()) >= STONE_KILL_MIN_SPEED;
end

-- Swinging hammer trap (Level15): two ProceduralGeometry cylinders (HammerHandle_n = root, HammerHead_n) joined by a
-- PhysicsCompoundConnectionComponent into one body, which swings sideways on a JointHingeActuatorComponent (ping-pong).
-- Both have Category Danger and TagName Hammer. A hit is a blow, not a spike: HAMMER_HIT.strength energy at once, the player
-- flies off in the swing direction and gets the normal i-frames (see onPlayerDangerContact in PrehistoricLax.lua).
-- Not in EnemyProfiles on purpose: the hammer is no enemy (no energy bar, no cudgel hits, no experience) and its damage is
-- the same in every difficulty.
HAMMER_TAG_NAME = "Hammer";
HAMMER_HIT =
{
    strength = 100,
    playerKnockbackHorizontal = 9.0, playerKnockbackUp = 5.0, playerKnockbackTime = 0.35
};

-- Rolling boulder (Level19, Mandrill2.lua): Category Danger, TagName Boulder (GeoidStone.mesh). The mandrill on the hill lets one roll
-- down every MANDRILL2.interval seconds, the player has to jump over them. A hit is a blow like the hammer: BOULDER_HIT.strength at once,
-- the player flies off in the rolling direction and gets the normal i-frames. Only while it rolls towards the player faster than
-- BOULDER_HIT.minSpeed (a boulder lying still or rolling away is harmless). Enemies are not hurt by it (only the trap stone kills them).
BOULDER_TAG_NAME = "Boulder";
BOULDER_HIT =
{
    strength = 60,
    minSpeed = 1.5,
    playerKnockbackHorizontal = 7.0, playerKnockbackUp = 5.0, playerKnockbackTime = 0.3
};

-- Whether the given game object moves towards the victim faster than minSpeed (m/s, the part of its velocity pointing at the victim).
-- Mine cart (Level23, SM_PROP_cart_01_0 and its wheels): Category Danger, TagName Cart. Lax jumps on it and rolls down the slope.
-- Racing fast enough into an enemy it crushes it like the trap stone (onDangerEnemyContact in MainGameObject.lua): the speed
-- towards the enemy (x only, see isRollingTowards) must be at least CART_KILL_MIN_SPEED. Bosses only bounce it off.
-- For the player it is harmless (no spike damage), he stands and rides on it, see onPlayerDangerContact.
-- Attention: not Category Weapon. Weapon | Player is not collideable (Lax would fall through it), the player controller ignores
-- Weapon for its ground rays (Categories All-Weapon-Fellow), and Weapon | Enemy is a Sensor (it would drive through the enemies).
CART_TAG_NAME = "Cart";
CART_KILL_MIN_SPEED = 1.5;            -- m/s, speed of the cart towards the enemy (was 4.0, the cart hardly ever killed)

-- Rolling sound of the cart, played by Cart.lua (LuaScriptComponent of the cart body) with its SimpleSoundComponent named
-- CART_ROLL.soundName (in the scene: SoundName roll2.wav, Loop true, Activated false, FadeInFadeOut 0 0). Speed dependent: it starts below minSpeed silent and deep, and reaches maxVolume and maxPitch at maxSpeed.
--   minSpeed:   m/s, below it the sound stops (above startSpeed it starts again, so it does not flicker at the threshold)
--   maxSpeed:   m/s, full volume and highest pitch
--   minVolume / maxVolume:  volume (0..100, like the Volume attribute) at minSpeed / maxSpeed
--   minPitch / maxPitch:    playback speed at minSpeed / maxSpeed (1 = original)
--   smoothing:  how fast the sound follows the speed (higher = faster), so bumps of the wheels do not wobble the sound
CART_ROLL =
{
    soundName = "Roll",
    startSpeed = 0.4,
    minSpeed = 0.2,
    maxSpeed = 10.0,
    minVolume = 15,
    maxVolume = 100,
    minPitch = 0.6,
    maxPitch = 1.3,
    smoothing = 6.0
};

---------------------------------------------------------------------------------------------------
-- Level40: the poisoned sea and the boats
---------------------------------------------------------------------------------------------------
-- Luizius has poisoned the sea of Level40. The water object for the player has TagName SEA.tagName, Water.lua treats it as 'sea' (see there):
--   biteDamage / biteInterval: energy per nip and seconds between two nips in the water (hurtPlayerByPoison in PrehistoricLax.lua)
--   firstBiteDelay:           seconds from falling in to the first nip
--   swimSpeedFactor:          share of the walk speed while swimming (pool: 0.6). Faster, so he gets back to the boat
--   jumpSpeed:                vertical speed of the jump out of the water (pool: 11)
--   blinkTime:                the player blinks this long after a nip (an enemy hit: PLAYER_IFRAME_TIME)
--   biteSoundName:            optional SimpleSoundComponent of the water object, played with every nip
--   surfaceY:                 world Y of the VISIBLE sea (the OceanComponent, 23). The player floats there and not at the top of the Sea
--                             trigger (22.5): before, he floated 0.6 m too deep, under the ocean surface and under the hull of the boat,
--                             and the camera (1 m over his feet) dived with him
--   floatDepth:               depth of his body center below surfaceY while floating (pool: 0.1). 0: shoulders out of the water, the
--                             camera stays above the waves
SEA =
{
    tagName = "Sea",
    -- Falling out of the boat costs fallDamage energy at once (the first nip), then biteDamage every biteInterval.
    fallDamage = 15,
    biteDamage = 5,
    biteInterval = 0.8,
    firstBiteDelay = 0.35,
    swimSpeedFactor = 0.85,
    jumpSpeed = 13.0,
    blinkTime = 0.3,
    biteSoundName = "Bite",
    surfaceY = 23.0,
    floatDepth = 0.0
};

-- The boats of Level40 (Boat.lua on each boat). Key: the NAME of the boat game object. A boat lies still until the player stands in it,
-- then it sails along X in 'direction' and stops at stopX (or at the X of a game object named "<boat name>_Stop", e.g. a Node, if there is one).
--   cruiseSpeed:    m/s while the player stands in it and presses nothing
--   pushSpeed:      m/s on top while he presses the walking key in the sailing direction, less against it (Lax pushes the boat)
--   minSpeed:       slowest speed against the sailing direction (negative = it drifts back a little)
--   acceleration:   m/s^2 to the wanted speed, brake: when the player is gone (fell into the water), the boat brakes with this
--   brake:          m/s^2
--   walkFactor:     share of the walk speed of the player while he stands in the boat, so he leans into it instead of walking off
--   airTime:        seconds the boat keeps sailing while the player is in the air above it (jumping over something)
--   uprightStiffness: how strongly the boat turns back to level (rad/s per rad of tilt), so jumping on the bow does not flip it
--   waterY:         world Y of the water surface. Below waterY - 0.3 the player counts as fallen into the water
--   stopDistance:   from this distance to stopX the boat brakes down to a crawl, then it lies at stopX
--   soundName:      optional SimpleSoundComponent of the boat (paddling / splashing, Loop true, Activated false), plays while it sails
-- Floating (the boat lay far too deep and did not move with the water). Boat.lua holds the KEEL (lowest point of the mesh)
-- at waterY - draft with a soft vertical speed, not the buoyancy alone (its density over the shell volume let it sink to the gunwale):
--   draft:          how deep the keel lies under waterY (m). More = deeper in the water
--   floatStiffness: vertical speed per meter away from the wanted height (1/s), maxFloatSpeed: at most this vertical speed (m/s)
--   floatCatchUp:   how fast a lasting offset (the gravity and the buoyancy pulling against it) is caught up (1/s), 0 = off
--   bobAmplitude / bobFrequency: up and down with the waves (m, Hz), each boat with its own phase
--   rockAngleDeg / rockFrequency: rocking along its length (degrees, Hz)
--   riderDip:       the boat sinks this much deeper while the player stands in it (m)
--   boardReach:     the player swimming within this distance (m) of the bow or the stern (or beside it) climbs in with jump
--   boardInset:     he is put this far inside from the bow / stern (m), dropped in from boardDrop over the gunwale
--   boardDrop:      m over the top of the boat

BOAT_COMMON =
{
    cruiseSpeed = 3.0,
    pushSpeed = 1.6,
    minSpeed = -0.5,
    acceleration = 1.5,
    brake = 3.0,
    walkFactor = 0.3,
    airTime = 1.6,
    uprightStiffness = 3.0,
    waterY = 23.0,
    stopDistance = 4.0,
    soundName = "Paddle",
    draft = 0.22,
    floatStiffness = 6.0,
    maxFloatSpeed = 2.0,
    floatCatchUp = 1.5,
    bobAmplitude = 0.07,
    bobFrequency = 0.45,
    rockAngleDeg = 2.5,
    rockFrequency = 0.32,
    riderDip = 0.06,
    boardReach = 2.5,
    boardInset = 0.6,
    boardDrop = 0.1
};

-- Block meters of the level editor: x = world X, the row y counts from the top: world Y = 60 - row (Level40 is 60 high).
-- Water from 181 to 578, surface row 37 -> Y 23. The island with the save point in the middle (about 372 .. 388).
BOATS =
{
    -- From the jetty on the right (Lax comes from Level39 top right) to the island
    Boat_1 = { direction = -1, stopX = 391.0 },
    -- From the island to the shore on the left (Level41)
    Boat_2 = { direction = -1, stopX = 184.0 }
};

-- The elder warns Lax about the poisoned water (Level40/PoisonElderLevel40.lua on the elder, Villager1.mesh like in Level4).
-- Once the player is right of triggerMinX .. triggerMaxX and below triggerMaxY for the first time, Lax smells the acid, the elder flies in,
-- warns him and flies away again. Only once per run (world flag).
--   hoverOffset:  where the elder hovers, relative to the player (x towards the water, i.e. to the left)
--   flyInTime / flyOutTime: seconds for the flight in and out
POISON_ELDER =
{
    flag = "PoisonElder_Level40",
    triggerMinX = 579.0,
    triggerMaxX = 600.0,
    triggerMaxY = 30.0,
    hoverOffset = Vector3(-3.0, 0.3, 0.5),
    flyInTime = 1.6,
    flyOutTime = 2.5,
    laxLine = "Phew! What stinks like acid here? Did somebody pickle the whole sea?",
    elderLines =
    {
        "Lax, careful with the water! That rascal Luizius has poisoned it.",
        "Stay in the boat. Every second in there eats at your energy!"
    },
    laxAnswer = "Luizius... I will pickle HIM."
};

-- The poison fish of Level40 (PoisonFish.lua, PoisonFish.mesh with the animation "Swim"). No physics, the script moves them. Each one jumps
-- only while the player is within zoneHalfWidth of the place where it was put.
--   interval / intervalRandom: pause under water between two jumps (seconds, plus a random part up to intervalRandom)
--   warnTime:          its back shows at the surface this long before it jumps (the warning)
--   jumpTime / jumpLength: duration and length of the leap along X. Its top is where the player will be then
--   peakAbovePlayer:   height of the top over the feet of the player (chest height: ducking or jumping lets it pass)
--   peakInWater:       the same, if the player is in the water (it snaps at him)
--   maxPeak:           the top is never higher than this over the water
--   playerHeight / playerDuckHeight: the body of Lax for the touch test (capsule of the player in global.scene), hitHalfWidth / hitRadius
--   damage:            energy per touch (hurtPlayerByPoison, with the short blink of the sea)
--   bubbleTime:        before the warning, the water bubbles this long where it will come up ("the fish come out of nowhere").
--                      The ParticleFxComponent named bubbleParticleName of the fish (template PoisonFishBubbling, PoisonFish.particle2)
--   bubbleDepth:       the fish waits this deep under waterY meanwhile (invisible), its particle OffsetPosition lifts the bubbles to the surface
POISON_FISH =
{
    waterY = 23.0,
    zoneHalfWidth = 14.0,
    interval = 2.2,
    intervalRandom = 1.6,
    warnTime = 0.7,
    jumpTime = 1.2,
    jumpLength = 7.0,
    peakAbovePlayer = 1.0,
    peakInWater = 0.5,
    -- Ducking does not help: the top of the arc follows him down to this height over his feet, at most peakFollowSpeed m/s
    peakWhenDucking = 0.35,
    peakFollowSpeed = 4.0,
    -- The lowest top of the arc over the water surface (the ducking player in the boat stands just above it)
    minPeakAboveWater = 0.25,
    maxPeak = 4.0,
    playerHeight = 1.32,
    playerDuckHeight = 0.66,
    hitHalfWidth = 0.4,
    hitRadius = 0.15,
    damage = 8,
    bubbleTime = 1.2,
    bubbleDepth = 0.8,
    bubbleParticleName = "Warn"
};

-- The cart must not tip over (Lax jumped on its front end and it flipped forward): not Lua anymore. The GroundAlignComponent of the cart
-- (Level23.scene) drives its turn around z to the slope under it in every physics step, and in the air it turns only between -40 and 40 degrees.

function isDeadlyCart(gameObject, victimGameObject)
    if (nil == gameObject or gameObject:getTagName() ~= CART_TAG_NAME) then
        return false;
    end
    return true == isRollingTowards(gameObject, victimGameObject, CART_KILL_MIN_SPEED);
end

function isRollingTowards(gameObject, victimGameObject, minSpeed)
    if (nil == gameObject or nil == victimGameObject) then
        return false;
    end
    local physicsActiveComponent = gameObject:getPhysicsActiveComponent();
    if (nil == physicsActiveComponent) then
        return false;
    end
    local velocity = physicsActiveComponent:getVelocity();
    -- Only sideways: the boulder rolls down a slope, the player stands higher or lower than its centre.
    local deltaX = victimGameObject:getPosition().x - physicsActiveComponent:getPosition().x;
    if (math.abs(deltaX) < 0.001) then
        return velocity:length() >= minSpeed;
    end
    if (deltaX < 0) then
        return -velocity.x >= minSpeed;
    end
    return velocity.x >= minSpeed;
end

-- Heavy blow (black belt, second attack key): the arm goes up over the head and comes down in an arc.
-- Advantage: more damage and the enemies fly further. Disadvantage: it takes longer than the punch.
HEAVY_ATTACK_DAMAGE_FACTOR = 2.0;     -- damage = normal cudgel damage * this factor
HEAVY_ATTACK_KNOCKBACK_FACTOR = 1.7;  -- enemies are thrown this much further (death knockback, pterodactyl hit knockback)
HEAVY_ATTACK_SPEED = 0.7;             -- playback speed of "Boy 1 Punch 2" (the punch runs at 1.0), lower = slower blow
-- The part of the blow that hurts, as a fraction of the clip: from the arm coming forward over the head until it is down.
HEAVY_ATTACK_HIT_START = 0.45;
HEAVY_ATTACK_HIT_END = 0.75;

-- Directional swings: up + attack swings the cudgel up over the head (enemies above Lax), down + attack in the air chops below his feet
-- and bounces him off the enemy he hits (PrehistoricLax.lua getSwingDirectionFromInput / bounceFromDownSwing, WeaponStick.lua). Down on the
-- ground stays the ducked normal swing. The clips come from the Blender script create_lax_directional_swings.py; without them the normal swing.
DIRECTIONAL_SWING =
{
    upClip = "Boy 1 Swing Up",
    downClip = "Boy 1 Swing Down",
    -- Playback speed of the clips (the punch runs at 1.0).
    upSpeed = 1.0,
    downSpeed = 1.0,
    -- The part of the swing that hurts, as a fraction of the clip. The clips are the punch with the arm turned up / down (Blender script),
    -- so the same window as the punch (ATTACK_HIT_START / ATTACK_HIT_END in PrehistoricLax.lua).
    upHitStart = 0.35,
    upHitEnd = 0.75,
    downHitStart = 0.35,
    downHitEnd = 0.75,
    -- Upward speed of the bounce off an enemy below (the jump has 15).
    downBounceVelocity = 11.0
};

-- How much further an enemy flies, sent along by WeaponStick.lua in EnemyHitEvent and EnemyDeadEvent. 1 when not set.
function getKnockbackFactor(eventData)
    local factor = eventData["knockbackFactor"];
    if (nil == factor) then
        return 1.0;
    end
    return factor;
end

-- Enemies
ENEMY_ENERGY_BAR_TIME = 1.0;          -- how long an enemy's energy bar stays visible after a hit

-- Enemies far away from the player sleep: no path follow AI, no animation and nothing else of their lua update.
-- Hysteresis: an enemy wakes up within the wake distance, but only falls asleep again beyond the (bigger) sleep
-- distance, so it does not flicker on and off at the border. The wake distance must be bigger than the visible part
-- of the level, so nobody wakes up in view. Only enemies whose profile says 'canSleep = true' sleep at all, every
-- other enemy (and every boss) is always awake. See updateEnemySleep.
-- enabled = false switches the whole thing off, every enemy is then simply always awake.
ENEMY_SLEEP = {
    enabled = true,
    wakeDistanceX = 25.0,
    wakeDistanceY = 15.0,
    sleepDistanceX = 30.0,
    sleepDistanceY = 18.0,
};

-- Anti gravity fields (AntiGravity.lua): the vertical speed of everybody inside is steered towards liftSpeed. The
-- gravity of the visitor is set every frame to (liftSpeed - vertical speed) * gain, clamped to maxAcceleration.
-- Higher gain = turns a falling player around faster. Leaving the field restores the visitor's own gravity.
ANTI_GRAVITY = {
    liftSpeed = 10.0,
    gain = 12.0,
    maxAcceleration = 90.0
};

-- Look of the enemy energy bars (ValueBarComponent), the same for every enemy. The height above the
-- enemy is 'energyBarOffsetY' in its profile.
ENEMY_ENERGY_BAR_WIDTH = 1.0;
ENEMY_ENERGY_BAR_HEIGHT = 0.1;
ENEMY_ENERGY_BAR_BORDER = 0.025;
ENEMY_ENERGY_BAR_FILL_COLOR = Vector3(0.85, 0.10, 0.06);
ENEMY_ENERGY_BAR_FRAME_COLOR = Vector3(0.05, 0.04, 0.03);

---------------------------------------------------------------------------------------------------
-- Save game and player progress
--
-- Two storages are involved and they have different life times:
--
--   The AttributesComponent on the main game object belongs to the SCENE. It holds the start values from
--   the editor and is the working copy the HUD reads from. A scene change rebuilds it, so without the
--   helpers below everything would be back to the editor values after every level.
--
--   The global values of the GameProgressModule live in the AppStateManager. They survive every scene
--   change, and saveProgress writes them into the save game.
--
-- So the global values are the truth, the component is the working copy: MainGameObject.lua pulls in
-- connect and pushes in disconnect. Between two levels NO file is involved, only at a save point.
--
-- The save game holds ONLY the global values (attributes, world flags, the index of the used save
-- point), no scene snapshot. The world is rebuilt from the authored scene on every load, with the world
-- flags (taken items, defeated bosses, pulled levers) applied on top, see applyWorldState.
--
-- Everything another script has to call must live HERE: the functions of a script are only visible
-- inside that script, init.lua is the one place all of them share.
---------------------------------------------------------------------------------------------------

-- State that scripts have to share at runtime. A table, because a script can not write to a global of
-- another one, but all of them can change the fields of the same table.
-- Attention: init.lua is run again at EVERY scene start (GameObjectController::start -> runInitScript). So the table must
-- survive that: a flag set before changeScene (e.g. restoreExploration in loadGame) would otherwise be reset to false,
-- before the next scene could read it (the exploration map of a loaded save game was never restored).
Session = Session or {};

-- true from the moment the dead player starts the reload until the next scene is connected. While it
-- is set, the dead values must not be pushed to the global values, see MainGameObject.lua.
if (nil == Session.isRespawning) then
    Session.isRespawning = false;
end

-- true after a save game has been loaded or a new run has been started. The exploration map of the next scene
-- that has one then takes over the state from the global values, see applyExplorationState.
if (nil == Session.restoreExploration) then
    Session.restoreExploration = false;
end

-- The save game of the run that is being played: set by saveGame and loadGame, cleared by a new run (Session.runSaveName,
-- nil until then). A death goes back to THIS save game, never simply to the newest one of the player: that one can belong
-- to an older run. Start in the menu with existing save games began in Level1, and the first death loaded the old save
-- game in Level5. See getRunSaveName.
-- true after Start in the menu or a death without a save point: this run has no save game until a save point is reached.
if (nil == Session.isNewRun) then
    Session.isNewRun = false;
end

-- Seconds played in this run, counted by the GameState (updatePlayTime in PrehistoricLax.lua) and saved with every save game. A death
-- keeps counting, only a new run starts at 0 and a save game loaded from the menu at its own time (Session.restorePlayTime, see
-- readSaveGame). Menus and cutscenes do not count: the GameState is paused meanwhile.
if (nil == Session.playTime) then
    Session.playTime = 0;
end
if (nil == Session.restorePlayTime) then
    Session.restorePlayTime = false;
end

SAVE_GAME_NAME = "save1";
-- The scene a death without a save point starts over in (startNewRun). Level1, NOT the intro: the intro (Prehistory) runs only once,
-- in its own PrehistoryState, when a new game is started from the menu.
START_SCENE_NAME = "Level1";

-- The music of each level, played by the GameState (not by a SimpleSoundComponent in the scene).
--   key:   the scene name (without .scene)
--   value: a list of ogg files (streamed). One entry: it is looped. Several entries: they are played one after the
--          other, always in turn (1, 2, 1, 2, ...), e.g. "Level 2 - ..." and its variant "Level 2_2 - ...".
--          A single string instead of a list still works, like a list with one entry.
-- If the next scene has the piece that is playing now in its list, the music just goes on without a break and the
-- list of the new scene goes on from there. Otherwise the old music fades out and the first piece of the new list fades
-- in. A scene without an entry is silent (the music fades out).
-- Lua scripts get the playing music via getLevelMusic() (may be nil), e.g. for the spectrum analysis in SavePoint.lua.
-- Area 1 (every scene that had "Level 1 - ..." music, without the bosses): three pieces in turn (AudioJungle, see THIRD_PARTY_LICENSES.md).
AREA1_MUSIC = { "AJ_FoxRock_IndiePunk.ogg", "AJ_FoxRock_PopRock.ogg", "AJ_ebunny_RockStar.ogg" };
-- Area 2 (every scene that had "Level 2 - ..." music, without the bosses): two pieces in turn (GameDev Market +
-- AudioJungle, see THIRD_PARTY_LICENSES.md).
AREA2_MUSIC = { "GDM_OISSMusic_RomanticSkaterPunkRock.ogg", "AJ_FoxRock_UpbeatPositiveRock.ogg" };
-- Area 3 (every scene that had "Level 3 - ..." music, the canyon, without the bosses): three pieces in turn (GameDev Market +
-- AudioJungle, see THIRD_PARTY_LICENSES.md).
AREA3_MUSIC = { "GDM_OISSMusic_EmotionalPunkRock.ogg", "AJ_theMime_CinematicRock.ogg", "AJ_FoxRock_DrivingEnergeticRock.ogg" };
-- Area 4 (every scene that had "Level 4 - ..." music, the jungle and the ocean): for now one piece, looped (AudioJungle,
-- see THIRD_PARTY_LICENSES.md).
AREA4_MUSIC = { "AJ_FoxRock_InspirationalDubstep.ogg" };
-- Every boss level: one piece, looped, played at 75 % (LEVEL_MUSIC_SPEED) (AudioJungle, see THIRD_PARTY_LICENSES.md).
BOSS_MUSIC = { "AJ_ShinyBirds_GothicHalloweenRock.ogg" };

LEVEL_MUSIC =
{
    Level1 = AREA1_MUSIC,
    Level2 = AREA1_MUSIC,
    Level3 = AREA1_MUSIC,
    Level4 = AREA1_MUSIC,
    Level6 = AREA1_MUSIC,
    Level7 = AREA1_MUSIC,
    Level8 = AREA1_MUSIC,
    Level9 = AREA1_MUSIC,
    Level10 = AREA1_MUSIC,
    Level5 = BOSS_MUSIC,
    Level11 = BOSS_MUSIC,
    Level12 = AREA1_MUSIC,
    -- The desert: the two variants of the Moonlit Castle Run, in turn.
    Level13 = AREA2_MUSIC,
    Level14 = AREA2_MUSIC,
    -- Right of Level7, back in the jungle: the first music again.
    Level15 = AREA1_MUSIC,
    -- Left of Level14, still the desert.
    Level17 = AREA2_MUSIC,
    -- Right of Level14, still the desert.
    Level16 = AREA2_MUSIC,
    -- Right of Level16, still the desert.
    Level18 = AREA2_MUSIC,
    -- Below Level18.
    Level19 = AREA2_MUSIC,
    -- Right of Level19, still the desert.
    Level20 = AREA2_MUSIC,
    -- Secret level below Level20 (treasure room), still the desert.
    Level21 = AREA2_MUSIC,
    -- Tower above Level21 (spike sliders, long stairs), still the desert.
    Level22 = AREA2_MUSIC,
    -- Below Level22 (ride sliders over the spikes, conveyors, stairs), still the desert.
    Level23 = AREA2_MUSIC,
    -- Waterfall hall between Level23 and the secret LevelS2, still the desert.
    Level24 = AREA2_MUSIC,
    -- The secret level behind the crumble wall of Level3, same music.
    LevelS1 = AREA1_MUSIC,
    -- The secret level behind the crumble wall of Level24 (the diving goggles), same music as Level24.
    LevelS2 = AREA2_MUSIC,
    -- Below Level24 (the deep pool, the spear throwing deer), still the desert.
    Level25 = AREA2_MUSIC,
    -- Above Level25 behind the red trapdoor (the pyramid with the teleporter, the wild mammoth), still the desert.
    Level26 = AREA2_MUSIC,
    -- The giant tree in the jungle.
    Level27 = AREA2_MUSIC,
    -- The arena of the two sabertooth cats (third boss).
    Level28 = BOSS_MUSIC,
    -- The flooded shaft behind the red door of Level28 (connects Level15, Level28, Level30 and Level39), same music as Level27.
    Level29 = AREA2_MUSIC,
    -- Area 3, the canyon (from Level30 on).
    Level30 = AREA3_MUSIC,
    -- The canyon with the water maze (between Level30, Level33 and Level38), same music as Level30.
    Level31 = AREA3_MUSIC,
    -- The labyrinth in the fog with the lions (between Level31, Level34 and Level37), same music as Level30.
    Level33 = AREA3_MUSIC,
    -- The long corridors with the ride sliders (between Level33 and Level35), same music as Level30.
    Level34 = AREA3_MUSIC,
    -- The boss of the canyon (brachiosaurs in the pits), same music as Level30 until there is a boss track.
    Level35 = BOSS_MUSIC,
    -- The long canyon with the rope bridges, the ride sliders and the fog (between Level35 and Level37), same music as Level30.
    Level36 = AREA3_MUSIC,
    -- The cave above Level36 (the blind passage, the conveyor with the frogs, Agathe's flowers), between Level33 and Level36, same music as Level30.
    Level37 = AREA3_MUSIC,
    -- Above Level31 (up the shaft out of the water maze): the portal, later the village with Emma and the shop. Same music as Level30 until it gets its own.
    Level38 = { "GDM_FicusProsound_ThiefCatLoop.ogg" },
    -- Area 4, the jungle (from Level39 on): Luizius' day/night machine, the ankylosaurs. Same music as Level27 until it gets its own.
    Level39 = AREA4_MUSIC,
    -- The ocean below Level39 (the boat ride over the poisoned sea, the island). Same music as Level39 until it gets its own.
    Level40 = AREA4_MUSIC,
    -- The ice shaft below Level40 (ice ramps, conveyors, the way on to Level42). Same music as Level39 until it gets its own.
    Level41 = AREA4_MUSIC,
    -- The jungle corridor below Level40 (ice slide from Level41, big jungle platform, log pillars, save point far right).
    -- Until the stampede is survived, TRexChase.lua keeps this music off (silence, then the music of the stampede from
    -- TREX_CHASE.musicStartX on); survived, it comes back. Visits after that: this music as usual.
    Level42 = AREA4_MUSIC,
    -- TODO (Content): music of every new level. Without an entry
    -- the level is silent. The ogg file must be in the media folder of the project. Pattern:
    -- Level11 = { "Level 1 - Awakening Moon Overworld.ogg" },
    -- Level12 = { "<My Own Track>.ogg", "<My Own Track>_2.ogg" },
};

-- Speed of a piece of LEVEL_MUSIC (OpenAL pitch: faster/slower AND higher/deeper), keyed by its file name. Missing = 1 (normal).
-- Applied every frame by updateLuckyStar in PrehistoricLax.lua, together with the lucky star (LUCKY_STAR.musicPitch on top).
-- A scene with several pieces gets the speed only if all its pieces have the same one (Lua does not know which piece plays).
-- The boss music at 75 %.
LEVEL_MUSIC_SPEED =
{
    ["AJ_ShinyBirds_GothicHalloweenRock.ogg"] = 0.75
};
-- A slower level music (LEVEL_MUSIC_SPEED below 1, e.g. the boss music) plays at normal speed (1), while the player has only this part
-- of his max energy left or less (0.1 = 10 %). Back to its own speed, when he heals, or when he is broken (energy 0) and respawns.
LEVEL_MUSIC_LOW_ENERGY_FRACTION = 0.1;
-- Attention: the menu music is NOT here, it is set in C++ (MenuStateMyGui.cpp, "Lines Of Code.ogg"). A cutscene state plays its own music.

-- Cutscenes that run once, before the first talk to an NPC ('Talk' verb, talkToNpc in PrehistoricLax.lua).
--   key:   the game object name of the NPC
--   state: the AppState that is pushed on top of the GameState. It pops itself at the end of the cutscene or when skipped.
--   flag:  world flag, set when the cutscene starts. So it runs once per run, and a save game remembers it.
-- After the cutscene the NPC talks as usual. Only in the real game, in the editor the NPC just talks.
CUTSCENES_BEFORE_TALK =
{
    EmmaLevel5 = { state = "BehindTheScenesLevel5State", flag = "BehindTheScenes_Level5" },
    -- The elder shows the treasure chest of the geocache of Level10, before Agathe tells her riddle (GEOCACHES).
    PrehistoricAgathe = { state = "BehindTheScenesLevel10State", flag = "BehindTheScenes_Level10" },
    -- The elder and Emma at her shop: Emma puts a bomb onto the shelf, they talk about items for gold coins (Level38BehindTheScenes).
    EmmaLevel38 = { state = "BehindTheScenesLevel38State", flag = "BehindTheScenes_Level38" },
    -- TODO (Content): further cutscenes before a first talk. The state must be registered in C++ like BehindTheScenesLevel5State,
    -- the flag must be unique. Pattern:
    -- EmmaLevel9 = { state = "<MyCutscene>Level9State", flag = "<MyCutscene>_Level9" },
};

-- The speedrun elder in Level4 (SpeedrunElderLevel4.lua): only there for whoever reaches Level4 within maxPlayTime seconds of play time
-- (Session.playTime). 'Yes' to his offer sets the player to targetLevel. The flag is set after the answer, so he comes once per run.
SPEEDRUN_ELDER =
{
    maxPlayTime = 60,
    targetLevel = 50,
    flag = "SpeedrunElder_Level4"
};

-- NPCs that are not there (hidden by their script, e.g. the speedrun elder when the player was too slow or after he left). They stay in the
-- scene, but are no point of interest, see getPointOfInterestDistance in PrehistoricLax.lua. Key: the game object id.
-- Attention: not deleted, the list of points of interest holds the game objects (see takeItem and the crash with deleted items).
Session.npcAway = Session.npcAway or {};

function setNpcAway(gameObjectId, away)
    if (true == away) then
        Session.npcAway[gameObjectId] = true;
    else
        Session.npcAway[gameObjectId] = nil;
    end
end

function isNpcAway(gameObject)
    return true == Session.npcAway[gameObject:getId()];
end

-- The teleporters (stone rings with a portal, "Stargate"), see PlayerTeleport.lua and TeleportState in PrehistoricLax.lua.
-- Every level with a teleporter is listed here. 'Use' in front of one shows the other teleporters as a list (SpeechDecisionComponent
-- "Teleport" of the player in global.scene), so with many teleporters nobody has to travel through all of them one after another.
-- A teleporter is only offered as a target, once the player has been in its level (world flag Teleporter_<scene>, part of the save game).
--   scene:  the level.
--   label:  the line in the list (English, translated by Translations/German.txt).
--   portal: the game object of the portal (category PointOfInterest, TagName Teleporter, with a PhysicsArtifactComponent).
--   glass:  the shimmering surface in the portal (optional). It is hidden while the tunnel is shown, else it shines through the effect.
-- Each of these levels needs three game objects with a NodeComponent (the waypoints of the player): TELEPORT.frontName on the walking
-- line in front of the portal, TELEPORT.insideName inside it and TELEPORT.exitName on the walking line left of the portal (where he
-- comes out to). The front one has an ExitComponent without direction (Exit Direction 0 0, Source = PrehistoricLax), it places the
-- arriving player. And a CompositorEffectStargateTravelComponent on the GameCamera.
TELEPORTERS =
{
    { scene = "Level7", label = "Level 7 - The red door", portal = "Portal2_0", glass = "Geometry_2" },
    { scene = "Level17", label = "Level 17 - The waterfall", portal = "Portal2_0", glass = "Geometry_2" },
    { scene = "Level26", label = "Level 26 - The pyramid behind the red door", portal = "Portal2_0", glass = "Geometry_2" },
    { scene = "Level38", label = "Level 38 - The village above the canyon", portal = "Portal2_0", glass = "Geometry_2" },
    -- TODO (Content): further teleporters. Pattern:
    -- { scene = "Level<N>", label = "Level <N> - <Something the player remembers>", portal = "<Portal game object>", glass = "<Glass game object>" },
};

TELEPORT =
{
    frontName = "TeleporterFront",
    insideName = "TeleporterInside",
    exitName = "TeleporterExit",
    -- The last line of the list: stay. B picks it too.
    stayOption = "Stay here",
    -- Walking into and out of the portal (speed of the path follow, see the AiPathFollowComponent of the player).
    walkSpeed = 2.2,
    -- A waypoint counts as reached this close (x/z), and the walk is cut short after this time, wherever he is.
    reachDistance = 0.35,
    walkTimeout = 6.0,
    -- The wormhole (CompositorEffectStargateTravelComponent on the GameCamera): seconds of the trip, then the scene changes.
    travelTime = 10.0,
    -- On arrival the end of the tunnel is seen for a moment, the player stands inside the portal meanwhile.
    arrivalTime = 1.5,
    -- His cry in the tunnel goes away after this time (the bubble would stay for the whole trip otherwise).
    travelLineTime = 1.8,
    -- Out of the portal he stands a moment, says sickLine, waits this long after it and then ...
    sickPause = 0.4,
    -- How hard he turns (applyOmegaForceRotateTo), like reading a plate.
    turnStrength = 10.0,
    -- Out of the portal: he turns to the right and ... see the ParticleFxComponent / SimpleSoundComponent "Vomit" of the player.
    -- The gush starts this long after the sick line, the whole thing takes vomitTime.
    vomitDelay = 0.35,
    vomitTime = 1.6,
    -- The first trip of a game always makes him sick, every later one with this chance (0 = never again, 1 = always).
    vomitChance = 0.35,
    -- Said before he walks in. One of the sets, at random.
    departureLines =
    {
        { "Wait... it takes me apart here and puts me back together over there?", "I really hope all my molecules come along. In the right order." },
        { "Ok, Lax. Deep breath. Molecules, stay together!" },
        { "If I come out with my nose on my elbow, I will have a word with that elder." },
        { "Chevron seven... locked. Whatever that means. Here I go!" }
    },
    -- Said when the tunnel opens.
    travelLine = "Aaaaaaaaaah!",
    -- Said when he stands outside the portal, before the vomiting.
    sickLine = "Oh no... I feel sick.",
    -- Said after the vomiting.
    afterVomitLine = "Ahh... better.",
    -- Said when he arrives without being sick. One of them, at random.
    arrivalLines =
    {
        { "Ok. Ten fingers. Ten toes. One nose. Still me." },
        { "Note to self: never eat before a trip through the stars." },
        { "Everything is still there. I think. Who has the extra toe?" },
        { "My molecules arrived. All of them. I counted." }
    },
    noTargetLine = "It hums, but it does not know where to go. Somewhere there must be another ring like this.",
    cancelLine = "Maybe later. My molecules like it here.",
    alreadyThereLine = "I am already here. Even my molecules know that."
};

-- The flag of a teleporter the player has been to, see TELEPORTERS.
function makeTeleporterFlagKey(sceneName)
    return "Teleporter_" .. sceneName;
end

-- The entry of TELEPORTERS of the given scene, or nil.
function getTeleporterOfScene(sceneName)
    for i = 1, #TELEPORTERS do
        if (TELEPORTERS[i].scene == sceneName) then
            return TELEPORTERS[i];
        end
    end
    return nil;
end

-- Every save point of the game, in any order. The save game stores only the INDEX of the one that was
-- used, because a number can be read back everywhere.
--   name:  the NAME of the save point game object in the editor. It is at the same time the target location
--          name the player is brought to, exactly like TargetLocationName of an ExitComponent, so a game
--          object with this name must exist in that scene.
--   scene: the scene the save point is in.
SAVEPOINTS =
{
    { name = "Savepoint_Level5", scene = "Level5" },
    { name = "Savepoint_Level3", scene = "Level3" },
    -- Attention: new save points always at the END, the save games store the index.
    { name = "Savepoint_Level4", scene = "Level4" },
    { name = "Savepoint_Level8", scene = "Level8" },
    { name = "Savepoint_Level10", scene = "Level10" },
    { name = "Savepoint_Level11", scene = "Level11" },
    { name = "Savepoint_Level13", scene = "Level13" },
    { name = "Savepoint_Level14", scene = "Level14" },
    { name = "Savepoint_Level19", scene = "Level19" },
    { name = "Savepoint_Level24", scene = "Level24" },
    -- Before the arena of the two sabertooth cats.
    { name = "Savepoint_Level28", scene = "Level28" },
    -- At the entrance of area 3, the canyon (plateau of the mesa, top right).
    { name = "Savepoint_Level30", scene = "Level30" },
    { name = "Savepoint_Level34", scene = "Level34" },
    -- Before the arena of the brachiosaurs (boss of the canyon), bottom right.
    { name = "Savepoint_Level35", scene = "Level35" },
    { name = "Savepoint_Level38", scene = "Level38" },
    -- Area 4, the jungle: on the platform right of the heavy bricks, before Luizius' machine.
    { name = "Savepoint_Level39", scene = "Level39" },
    -- Level39 top left, before the first brachiosaurus (from the left).
    { name = "Savepoint_Level39_2", scene = "Level39" },
    -- Level40, the ocean: on the land before the first boat (right) and on the island in the middle of the sea.
    { name = "Savepoint_Level40", scene = "Level40" },
    { name = "Savepoint_Level40_2", scene = "Level40" },
    -- Level42, right of the wooden wall SM_PROP_wall_wood_0: the elder builds it in front of Lax (ElderSavepointLevel42.lua, ELDER_SAVEPOINT).
    { name = "Savepoint_Level42", scene = "Level42" },
    -- Level41, the ice shaft: on the stone block in the upper part (x 28..33, top y 90).
    { name = "Savepoint_Level41", scene = "Level41" },
    -- TODO (Content): save points of the next levels (Level6, Level7, Level8, Level9 have none yet). Always append at the END, never
    -- reorder or remove an entry (index 7 would be the next one). The game object NAME in the scene must be exactly the name here.
    -- For the exploration map also add a SavePoint marker in global.scene (ExplorationMapComponent). Pattern:
    -- { name = "Savepoint_Level7", scene = "Level7" },
};

-- Save points that can not be used yet, key = NAME of the save point game object, e.g. the one the elder of Level42 is still building
-- (ElderSavepointLevel42.lua). 'Use' on it only says SAVEPOINT_LOCKED_LINE. Attention: 'or', init.lua runs several times per scene start.
SavepointLock = SavepointLock or {};
SAVEPOINT_LOCKED_LINE = "It is not finished yet. Better not touch it.";

-- true = additionally the whole scene as a snapshot. Only for one huge world where a lot changes, it
-- makes the save game big and freezes the layout of the level at the time of saving.
SAVE_SCENE_SNAPSHOT = false;

-- Three save games per player in a ring: the fourth save removes the oldest one. Every save game has the
-- player name plus date and time in its name, and a screenshot of exactly the same name:
-- "Player_2026-10-09_16-33-31" and "Player_2026-10-09_16-33-31.png".
SAVE_SLOT_COUNT = 3;

-- ATTENTION: the ending saveProgress gives the save game file. It is needed to delete the oldest one.
SAVE_FILE_ENDING = ".sav";
SCREENSHOT_ENDING = ".png";
-- Width of the save game picture in the load menu, in pixels.
SCREENSHOT_WIDTH = 640;

-- Which save games exist is written into a small text file in the same folder, one name per line, the
-- oldest first. A directory can not be listed from Lua.
SAVE_INDEX_ENDING = ".txt";

-- The play time of a save game in seconds, in a small text file of the same name. The load menu reads it from there: reading the save
-- game itself would replace the global values of the running game.
PLAY_TIME_ENDING = ".time";
-- The play time is in the global values of the save game too, a loaded run counts on from there.
PLAY_TIME_KEY = "PlayTime";

-- Set as soon as the save game has been looked at in this run: either loaded or a new run. It keeps the
-- connect of every following scene from loading again.
GAME_LOADED_FLAG = "GameLoaded";

-- Player attributes that survive a scene change and end up in the save game. They must exist with these
-- names in the AttributesComponent of the main game object.
-- WalkedDistance: the meters the player has covered in this run (walking, running, jumping, swimming), see updateWalkedDistance in
-- PrehistoricLax.lua. As an attribute it is saved with every save game, comes back with it and starts at 0 with a new run.
PLAYER_ATTRIBUTE_NAMES = { "Energy", "Strength", "Experience", "Ascension", "Level", "Coins", "KilledEnemies", "WalkedDistance" };
-- TODO (Content): a new player attribute that has to survive scene changes: first add it to the AttributesComponent of the main
-- game object (same name), then to the list above. Pattern: ..., "KilledEnemies", "<MyAttribute>" };

-- The values every new run starts with, see pullPlayerAttributesFromProgress. Attention: formerly the values of the AttributesComponent of the
-- main game object in global.scene were taken. They change with every test in the editor (e.g. Strength 50, Coins 14) and ended up
-- in the real game. Now the component values are never used as start values.
PLAYER_START_VALUES =
{
    Energy = PLAYER_BASE_ENERGY,
    Strength = 10,
    Experience = 0,
    Ascension = ASCENSION_BASE,
    Level = 1,
    Coins = 0,
    KilledEnemies = 0,
    WalkedDistance = 0,
    -- TODO (Content): the start value of a new player attribute (same name as in PLAYER_ATTRIBUTE_NAMES). Pattern:
    -- <MyAttribute> = 0,
};

-- Abilities that are unlocked during the game, see isWorldFlagSet.
ABILITY_CAN_SLIDE = "Ability_CanSlide";

-- The attributes of the player live in Lua only: Session.playerAttributes, Session survives every app state and scene change. There is no
-- AttributesComponent for them anymore. The one on the MainGameObject in global.scene was saved by the editor with the values of a test
-- (Coins 14, Experience 10, Killed Enemies 1 ...) and they turned up again and again in new runs. The global values only carry the
-- attributes into a save game (saveGame) and out of it (readSaveGame).
-- The HUD and the scripts use getPlayerAttribute(name): an object with getValueNumber / setValueNumber like the Variant of the component
-- before, so all of PrehistoricLax.lua works on as it was.
--
-- PLAYER_ATTRIBUTES_RUN_KEY is a marker in the global values. clearGlobalValues removes it (a new run, a loaded save game, a death without
-- save game, every test start in NOWA-Design), then the next scene takes the attributes again: from the global values if a save game brought
-- them, else PLAYER_START_VALUES. As long as the marker is there, the values in Lua are the running game and nothing overwrites them.
PLAYER_ATTRIBUTES_RUN_KEY = "PlayerAttributesRun";

local PlayerAttributeValue = {};
PlayerAttributeValue.__index = PlayerAttributeValue;

function PlayerAttributeValue:getValueNumber()
    local attributes = Session.playerAttributes;
    if (nil == attributes or nil == attributes[self.name]) then
        return PLAYER_START_VALUES[self.name] or 0;
    end
    return attributes[self.name];
end

function PlayerAttributeValue:setValueNumber(value)
    if (nil == Session.playerAttributes) then
        Session.playerAttributes = {};
    end
    Session.playerAttributes[self.name] = value;
end

-- One attribute of the player (a name of PLAYER_ATTRIBUTE_NAMES), with getValueNumber() and setValueNumber(value).
function getPlayerAttribute(attributeName)
    return setmetatable({ name = attributeName }, PlayerAttributeValue);
end

function getPlayerAttributeNumber(attributeName)
    return getPlayerAttribute(attributeName):getValueNumber();
end

-- Puts the values in place as the attributes of the running game and sets the marker, see PLAYER_ATTRIBUTES_RUN_KEY.
local function setPlayerAttributes(values, reason)
    Session.playerAttributes = values;

    local gameProgressModule = AppStateManager:getGameProgressModule();
    if (nil ~= gameProgressModule) then
        gameProgressModule:setGlobalNumberValue(PLAYER_ATTRIBUTES_RUN_KEY, 1);
    end

    log("[Attributes] " .. reason .. ": Energy " .. tostring(values.Energy) .. ", Strength " .. tostring(values.Strength) .. ", Level " .. tostring(values.Level) ..
        ", Experience " .. tostring(values.Experience) .. ", Coins " .. tostring(values.Coins) .. ", Killed Enemies " .. tostring(values.KilledEnemies) ..
        ", Walked Distance " .. tostring(values.WalkedDistance));
end

-- The attributes from the global values of a save game that has just been read. An older save game without one of them gets its start value.
function takePlayerAttributesFromSaveGame()
    local gameProgressModule = AppStateManager:getGameProgressModule();
    local values = {};

    for i = 1, #PLAYER_ATTRIBUTE_NAMES do
        local attributeName = PLAYER_ATTRIBUTE_NAMES[i];
        local globalValue = gameProgressModule:getGlobalValue(attributeName);
        if (nil ~= globalValue) then
            values[attributeName] = globalValue:getValueNumber();
        else
            values[attributeName] = PLAYER_START_VALUES[attributeName];
        end
    end

    setPlayerAttributes(values, "Save game");
end

-- Called in connect of every level (MainGameObject.lua, PrehistoricLax.lua). The running game keeps its values. Only when the marker is gone
-- (see PLAYER_ATTRIBUTES_RUN_KEY) the attributes are taken again: from a save game in the global values, or PLAYER_START_VALUES.
-- Testing in the editor: NOWA-Design clears the global values at every simulation start, so each test run is a new run. Its first
-- scene starts with the loadout of the scene (EDITOR_TEST_LOADOUTS) or EDITOR_TEST_ENERGY / EDITOR_TEST_STRENGTH, a scene change keeps
-- the values as in the real game.
function pullPlayerAttributesFromProgress()
    local gameProgressModule = AppStateManager:getGameProgressModule();

    if (nil ~= Session.playerAttributes and nil ~= gameProgressModule:getGlobalValue(PLAYER_ATTRIBUTES_RUN_KEY)) then
        do return end;
    end

    -- First scene of a test run in the editor: the loadout of this scene, if there is one (EDITOR_TEST_LOADOUTS).
    local loadout = nil;
    if (false == Core:isGame() and nil == gameProgressModule:getGlobalValue("Level")) then
        loadout = applyEditorTestLoadout();
    end

    local values = {};
    for i = 1, #PLAYER_ATTRIBUTE_NAMES do
        local attributeName = PLAYER_ATTRIBUTE_NAMES[i];
        local globalValue = gameProgressModule:getGlobalValue(attributeName);

        if (nil ~= globalValue) then
            values[attributeName] = globalValue:getValueNumber();
        else
            local startValue = PLAYER_START_VALUES[attributeName];
            if (nil ~= loadout) then
                startValue = getEditorTestLoadoutValue(loadout, attributeName);
            elseif (false == Core:isGame()) then
                if ("Energy" == attributeName) then
                    startValue = EDITOR_TEST_ENERGY;
                elseif ("Strength" == attributeName) then
                    startValue = EDITOR_TEST_STRENGTH;
                end
            end
            values[attributeName] = startValue or 0;
        end
    end

    setPlayerAttributes(values, "Attributes taken");
end

-- A new run (Start / Start (Hard) in the menu, a new player): the attributes are PLAYER_START_VALUES, right away.
function applyPlayerStartValues()
    local values = {};
    for i = 1, #PLAYER_ATTRIBUTE_NAMES do
        local attributeName = PLAYER_ATTRIBUTE_NAMES[i];
        values[attributeName] = PLAYER_START_VALUES[attributeName] or 0;
    end

    setPlayerAttributes(values, "New run: start values");
end

-- Before saving: the attributes go into the global values, the save game writes them into the file (see saveGame and makeSaveInfoLines).
function pushPlayerAttributesToProgress()
    local gameProgressModule = AppStateManager:getGameProgressModule();

    for i = 1, #PLAYER_ATTRIBUTE_NAMES do
        local attributeName = PLAYER_ATTRIBUTE_NAMES[i];
        gameProgressModule:setGlobalNumberValue(attributeName, getPlayerAttributeNumber(attributeName));
    end
end

-- World state: collected special items, defeated bosses, triggered mechanisms, unlocked abilities. All of
-- them are global values and therefore part of the save game.
--
-- Attention: the key has to stay the same across sessions. The game object NAME is unique within its scene,
-- its id is not - that one is handed out while loading.
-- Builds a key that is unique across the whole game and stays the same across sessions: the scene
-- name plus the game object name. The object NAME is unique within its scene, its id is not - that
-- one is handed out while loading.
function makeWorldFlagKey(gameObject)
    return AppStateManager:getGameProgressModule():getCurrentSceneName() .. "_" .. gameObject:getName();
end

function isWorldFlagSet(key)
    local globalValue = AppStateManager:getGameProgressModule():getGlobalValue(key);
    if (globalValue == nil) then
        return false;
    end
    return globalValue:getValueNumber() > 0;
end

function setWorldFlag(key)
    -- A number and not a bool on purpose: setGlobalNumberValue is the one setter that is bound for both.
    AppStateManager:getGameProgressModule():setGlobalNumberValue(key, 1);
end

-- Switch for TESTING. The world state (pulled levers, taken items, defeated bosses) is applied and the
-- save game is loaded at the start only in the real game (Core:isGame()), never while testing in the
-- editor - there the world is always exactly as authored: levers can be pulled again, the boss is
-- there every time. Set WORLD_STATE_ACTIVE to false to get the same in the real game.
WORLD_STATE_ACTIVE = true;

function isWorldStateActive()
    return true == WORLD_STATE_ACTIVE and true == Core:isGame();
end

-- Levers. One flag per lever, so a pulled lever stays pulled for the whole run and is cleared again
-- by startNewRun() after a death. The 'Lever_' prefix only namespaces the key, so it stays readable
-- in the save game: "Lever_Level5_Lever1_0".
-- Opened key locks (yellow, red ...), see the action "unlock" in PrehistoricLax.lua. Two flags: the lock itself and "any lock of
-- this scene" (Lock_<Scene>_Any), so LEVEL_MYSTERIES does not depend on the name of the door.
function setLockOpened(lockGameObject)
    setWorldFlag("Lock_" .. makeWorldFlagKey(lockGameObject));
    setWorldFlag("Lock_" .. AppStateManager:getGameProgressModule():getCurrentSceneName() .. "_Any");
    updateLevelMysteries();
end

-- A door with a key lock (TagName YellowKey, RedKey ..., see CLICK2POINT_LOCKS) that has been opened in this run. It stays open: after a
-- scene change applyWorldState removes it (Level6 <-> Level13, Level10 ...), so it never has to be opened twice. A death starts a new run
-- (startNewRun clears the global values), then the doors are closed again like everything else.
-- Attention: not only in the real game (isWorldStateActive), also while testing in the editor: there the global values are cleared when
-- the simulation starts, so within one test run an opened door stays open as well.
-- Two doors that are one passage, seen from both scenes (the red trapdoor between Level25 and Level26): opening one opens the other.
-- Key and value: "<Scene>_<Name>" like makeWorldFlagKey, both directions.
LINKED_LOCKS =
{
    Level25_Lock_Level25_Red = "Level26_Lock_Level26_Red",
    Level26_Lock_Level26_Red = "Level25_Lock_Level25_Red",
    -- Level28 <-> Level29: the red door on both sides of the passage, so nobody who comes from Level15 with the yellow key walks into Level28.
    Level28_Lock_Level28_Red = "Level29_Lock_Level29_Red",
    Level29_Lock_Level29_Red = "Level28_Lock_Level28_Red",
    -- Level15 <-> Level29: the yellow trapdoor in the floor of Level15 and the yellow trapdoor in the ceiling of Level29.
    Level15_Lock_Level15_Any = "Level29_Lock_Level29_Yellow",
    Level29_Lock_Level29_Yellow = "Level15_Lock_Level15_Any"
};

function isLockOpened(lockGameObject)
    if (nil == CLICK2POINT_LOCKS[lockGameObject:getTagName()]) then
        return false;
    end
    local key = makeWorldFlagKey(lockGameObject);
    if (true == isWorldFlagSet("Lock_" .. key)) then
        return true;
    end
    local linkedKey = LINKED_LOCKS[key];
    return nil ~= linkedKey and true == isWorldFlagSet("Lock_" .. linkedKey);
end

-- Trapdoor with a key lock (Level15 -> Level29): a door in the floor that hangs on an ACTIVE JointHingeComponent with the limits 0..0,
-- like the TiltPlatform of the stone trap. 'unlock' opens the limits, the trapdoor falls open by its own gravity and the player falls
-- down. A door without a hinge (the sliding doors) is not touched here.
TRAPDOOR_ANGLE = 100;                 -- degrees the opened trapdoor may swing to both sides (it hangs down at 90)
TRAPDOOR_KICK = 1.5;                  -- rad/s, wakes the sleeping trapdoor and lets the free side fall first

function openLockHinge(lockGameObject)
    local hinge = lockGameObject:getJointHingeComponent();
    if (nil == hinge) then
        do return end;
    end
    hinge:setLimitsEnabled(true);
    hinge:setMinMaxAngleLimit(Degree(-TRAPDOOR_ANGLE), Degree(TRAPDOOR_ANGLE));
    -- New limits alone do not wake a sleeping body, see TILT_PLATFORM_KICK. The pivot is the right edge, positive z turns the left side down.
    local physics = lockGameObject:getPhysicsActiveComponent();
    if (nil ~= physics) then
        physics:setOmegaVelocity(Vector3(0, 0, TRAPDOOR_KICK));
    end
end

-- Crumble walls (PhysicsCrumbleComponent, e.g. the secret passages of Level14). A smashed wall stays smashed for the whole run: the flag
-- "Crumble_<Scene>_<Name>" is set when it breaks (WeaponStick.lua), applyWorldState removes the wall when the scene is entered again.
-- Like the taken items only in the real game (isWorldStateActive), in the editor the wall is there at every test.
-- The flag can be listed in LEVEL_MYSTERIES, e.g. "Crumble_Level14_Frame Block_6".
function makeCrumbleFlagKey(wallGameObject)
    return "Crumble_" .. makeWorldFlagKey(wallGameObject);
end

function setWallCrumbled(wallGameObject)
    setWorldFlag(makeCrumbleFlagKey(wallGameObject));
    -- The wall may have been the last mystery of the level.
    updateLevelMysteries();
end

function isWallCrumbled(wallGameObject)
    return true == isWorldStateActive() and true == isWorldFlagSet(makeCrumbleFlagKey(wallGameObject));
end

function makeLeverFlagKey(leverGameObject)
    return "Lever_" .. makeWorldFlagKey(leverGameObject);
end

function isLeverPulled(leverGameObject)
    return true == isWorldStateActive() and true == isWorldFlagSet(makeLeverFlagKey(leverGameObject));
end

-- swingSign: +1 or -1, the side the lever swung to (see swingLever). It is kept in the flag itself (1 = +, 2 = -), so a pulled lever
-- stands on the same side after a scene change or a loaded save game. isWorldFlagSet only asks for > 0.
function setLeverPulled(leverGameObject, swingSign)
    local flagValue = 1;
    if (nil ~= swingSign and swingSign < 0) then
        flagValue = 2;
    end
    AppStateManager:getGameProgressModule():setGlobalNumberValue(makeLeverFlagKey(leverGameObject), flagValue);
end

function getLeverSwingSign(leverGameObject)
    local globalValue = AppStateManager:getGameProgressModule():getGlobalValue(makeLeverFlagKey(leverGameObject));
    if (nil ~= globalValue and globalValue:getValueNumber() > 1.5) then
        return -1;
    end
    return 1;
end

-- How far a lever swings from upright, in degrees, to the left or to the right.
LEVER_SWING_ANGLE = 30;
-- The side a lever swings to: towards the player who pulls it. Swings it the wrong way (away from him), set -1.
LEVER_PULL_DIRECTION = 1;

-- Levers that have swung in this scene, by game object id. Cleared in applyPulledLevers (every level connect).
local swungLeverIds = {};

-- Swings the lever to one side: swingSign +1 or -1. The angle comes from here, not from the scene: the TargetAngle and the limits in
-- Level5 (0..30) and Level11 (-30..0, target 0: it never moved) were different. Attention: JointComponent:setActivated(true) creates the
-- joint anew at the CURRENT pose, so a second activation added another 30 degrees (Level5: almost horizontal). It is activated only once
-- per scene, after that only the target angle changes.
function swingLever(leverGameObject, swingSign)
    local hinge = leverGameObject:getJointHingeActuatorComponent();
    if (nil == hinge) then
        log("[Lever] " .. leverGameObject:getName() .. " has no JointHingeActuatorComponent!");
        do return end;
    end

    hinge:setMinAngleLimit(Degree(-LEVER_SWING_ANGLE));
    hinge:setMaxAngleLimit(Degree(LEVER_SWING_ANGLE));
    hinge:setTargetAngle(Degree(LEVER_SWING_ANGLE * swingSign));

    local leverId = leverGameObject:getId();
    if (true ~= swungLeverIds[leverId]) then
        swungLeverIds[leverId] = true;
        hinge:setActivated(true);
    end
end

-- Puzzle levers (LEVER_PUZZLES below, the logic lives in LeverPuzzle.lua). Such a lever can be pulled again and again: performAction
-- does not ask isLeverPulled and does not set the lever flag, LeverState does not activate the components of its ReferenceId but
-- calls the puzzle, and the lever swings back to the middle afterwards. isPuzzleLever / pullPuzzleLever are defined in
-- PrehistoricLax.lua (they ask LeverPuzzle.lua, which knows the levers by their names in LEVER_PUZZLES).
-- Attention: no registration in the connect of a script anymore. The game object with LeverPuzzle.lua as LuaScriptComponent never
-- registered its levers (no log line of its connect), so the levers stayed normal levers. Now the player script asks the puzzle
-- module directly, like PyramidPuzzle.lua.

-- Switch for the log lines of the lever puzzles (setup, every pull, the state).
PUZZLE_LEVER_LOG = true;

function logPuzzleLever(text)
    if (true == PUZZLE_LEVER_LOG) then
        log("[PuzzleLever] " .. text);
    end
end

-- Lever puzzles (LeverPuzzle.lua, called by PrehistoricLax.lua). Key: the scene name (Core:getSceneName(), e.g. "Level25").
-- The levers must be pulled in the order of 'sequence'. Every right pull is one step further and moves the gates to the targets of
-- that step, a wrong pull lets everything rattle back to the start (step 0).
--   sequence:     names of the levers (TagName Lever) in the right order. One lever may appear several times.
--   gates:        the sliders (Category PuzzleSlider, JointSliderActuator, DirectionChange and Repeat off) and their target position
--                 for every step: targets[1] = start, targets[2] = after the 1st right pull ... (one more entry than 'sequence').
--                 The target is along the Pin of the slider; Min / MaxStopDistance in the scene must cover all targets.
--   linearRate:   m/s of the sliders (must be the LinearRate of the scene), restoreRate / restoreTime: fast move to a saved step
--   prize:        name of the item at the end; once it is taken the levers do nothing anymore
--   flagPrefix:   global value <flagPrefix>_Step
--   lines:        steps[n] = what the player says after the n-th right pull, wrong = after a wrong pull (back to the start),
--                 solved = once the prize is taken
-- Category PuzzleSlider (and not Slider): the sliders must be solid from the side (Slider/Player is OneWayCarrier, the player would
-- walk through the gate). PuzzleSlider/Player is Carrier, PuzzleSlider/Platform does not collide (the sliders move through the rock).
LEVER_PUZZLES =
{
    -- The lightning in the room at the top left (LightningBolt_0). Right lever Lever1_0 in the niche at the right, left lever Lever1_1
    -- on the cave floor at the left (cave painting next to it). Order: right, left, right.
    --   Start:        the shaft below the niche is closed (Block_107), from the top only the right lever can be reached.
    --   1. right:     the shaft gate sinks to the floor: down the shaft, over the stairs into the frog corridor, through the hole
    --                 at the left (the bridge Block_105 lies deep) into the crawl space and down to the left lever.
    --   2. left:      the shaft closes again, the bridge rises to the frog floor. Back up with the lift, over the top to the niche.
    --   3. right:     the shaft opens again, the bridge rises to the upper corridor (covers the hole) and the gate Block_101 sinks:
    --                 down the shaft, over the stairs, along the upper corridor straight into the room with the lightning.
    -- Wrong lever: everything back to the start. Checked with the real jump (about 3.7 m), only straight up jumps with free head room,
    -- the lift and walking: the hole above the shaft (Block_62 split, Block_108) gives the jump from the shaft gate into the niche
    -- free head room, it is the way out after the lightning.
    Level25 =
    {
        sequence = { "Lever1_0", "Lever1_1", "Lever1_0" },
        gates =
        {
            -- Gate in front of the room (Pin 0 -1 0): sinks 2 m in the last step, its top is then flush with the room floor.
            { slider = "Platform Block_101", targets = { 0, 0, 0, 2 } },
            -- Bridge in the hole of the upper corridor (Pin 0 1 0): crawl space (0), frog floor (3), upper corridor (6).
            { slider = "Platform Block_105", targets = { 0, 0, 3, 6 } },
            -- Shaft gate below the niche (Pin 0 -1 0): closes the shaft (0) or lies on the floor as a step (5).
            { slider = "Platform Block_107", targets = { 0, 5, 0, 5 } }
        },
        linearRate = 1.5,
        restoreRate = 20.0,
        restoreTime = 0.6,
        prize = "LightningBolt_0",
        flagPrefix = "Puzzle_Level25",
        lines =
        {
            steps =
            {
                { "Clack. Below me the floor of the shaft is sinking.", "There is a way down now." },
                { "Rumble... somewhere far away a stone rises.", "And the way back up is the long one again." },
                { "That was a big one! Something heavy sank at the top left." }
            },
            wrong = { "Clack! Everything rattles back to where it was.", "Wrong order. Back to the start." },
            solved = { "The lightning is mine. The levers can rest now." }
        }
    },
};

-- Conveyor levers (ConveyorLever.lua, called by PrehistoricLax.lua like LeverPuzzle.lua), in every scene, nothing to register per level.
-- A lever (TagName Lever, Category Mechanics, JointHingeActuatorComponent like every lever) whose name starts with leverNamePrefix turns
-- EVERY belt of the scene with the TagName conveyorTagName around (ProceduralConveyorLoopComponent + PhysicsArtifactComponent): each one
-- negates its own direction. The lever swings back to the middle and can be pulled again and again. The direction is a global value per
-- belt, so it stays after a scene change and in the save game, a death clears it.
CONVEYOR_LEVER =
{
    leverNamePrefix = "ConveyorLever",
    conveyorTagName = "ConveyorMechanics",
    -- What the player says after a pull
    lines = { "Clack! Now the belt runs the other way." },
    -- A conveyor lever in a scene without such a belt
    noConveyorLines = { "Clack. Nothing happens. Strange." }
};

-- Bosses are unique in the whole game, so there is no scene in the key: "Boss_Pterodactyl".
function isBossDefeated(bossName)
    return true == isWorldStateActive() and true == isWorldFlagSet("Boss_" .. bossName);
end

function setBossDefeated(bossName)
    setWorldFlag("Boss_" .. bossName);
    -- A boss can be part of the mysteries of its level (e.g. Level11: the mammoth and the yellow key).
    updateLevelMysteries();
end

-- The boss fight is won (BossDefeatedEvent, see VictoryState in PrehistoricLax.lua): first the jingle, Lax can not move, stands normally,
-- turns to the camera and makes 1-2 small jumps of joy, then he looks into the camera; then the gates of the arena (Category BossAreaDoor) go up.
BOSS_VICTORY =
{
    -- SimpleSoundComponent on the player in global.scene (AudioJungle "Hard Rock Logo" by Fox-Rock, see THIRD_PARTY_LICENSES.md)
    soundName = "Victory",
    -- How long Lax cheers and can not move; the gates open afterwards (the jingle is about 5 s long)
    time = 5.0,
    -- He first stands normally (idle) this long and turns to the camera
    standTime = 0.6,
    -- Small jumps of joy (normal jump + landing), 0 = he only stands and looks into the camera
    hopCount = 2,
    -- Speed of a jump (m/s up, gravity 29.9: 6 m/s = about 0.6 m high), 0 = no jumps
    hopVelocity = 6.0,
    -- Time in the air of one jump (2 * hopVelocity / gravity), then the landing animation
    hopAirTime = 0.4,
    -- Time on the ground between the landing and the next jump
    hopPause = 0.35,
    -- The level music (the boss music) pauses while the jingle plays and goes on afterwards
    pauseLevelMusic = true,
    -- The gates: only the new target into the living slider joint, see BossAreaMechanics.lua
    doorRate = 2,
    doorTarget = 5,
    -- What he says when the gates go up (nothing if empty)
    lines = { "Yeah! Who is next?", "That's how we do it in the stone age!", "Ha! The way is free." }
};

-- Opens every gate of the arena (Category BossAreaDoor). Attention: NO setActivated(true) here, the joint is alive since the door closed,
-- activating would create a new joint that measures from where the door stands now (see BossAreaMechanics.lua). The rate is positive,
-- the direction comes from the difference between the current position and the target.
function openBossAreaDoors()
    local areaDoors = AppStateManager:getGameObjectController():getGameObjectsFromCategory("BossAreaDoor");
    for key, areaDoor in pairs(areaDoors) do
        local areaDoorGameObject = AppStateManager:getGameObjectController():castGameObject(areaDoor);
        local slider = areaDoorGameObject:getJointSliderActuatorComponent();
        if (nil ~= slider) then
            slider:setLinearRate(BOSS_VICTORY.doorRate);
            slider:setTargetPosition(BOSS_VICTORY.doorTarget);
        end
    end
end

-- Called by a boss script when the fight is won: the player's script does the rest (victory, then the gates).
function sendBossDefeated(bossName)
    local eventData = {};
    eventData["bossName"] = bossName or "";
    AppStateManager:getScriptEventManager():queueEvent(EventType.BossDefeatedEvent, eventData);
end

-- Pickups that come back every time the level is loaded (TagName). Everything else the player takes is
-- gone for good.
-- Attention: Energy (the meat) formerly came back too. Now it fills the energy completely and is gone for good.
-- Attention: the coins formerly came back too (Coin = true), so a level full of coins could be mined again and again. Now every
-- collected coin is gone for good, see setCoinCollected.
RESPAWNING_PICKUP_TAGS = { };
-- TODO (Content): pickups that come back at every level load (TagName). Pattern: { <MyTagName> = true };

-- Collected coins. Every coin is remembered by its name like a taken item ("Item_<Scene>_<Name>", makeItemFlagKey), so
-- applyWorldState deletes it at the next visit of the level, whatever level it is and however many coins it has: there is
-- nothing to register per level. The flags are run state like everything else: a death (startNewRun) clears them together with
-- the Coins attribute, the save game keeps them.
-- Attention: the coin names must be unique within a scene (CoinCrown_0, CoinCrown_1 ...). The editor names clones that way.
-- Per level the number of collected coins is counted as well ("CoinsCollected_<Scene>"), e.g. for the shop or the map later,
-- see getCollectedCoinCount.
function setCoinCollected(coinGameObject)
    local key = makeItemFlagKey(coinGameObject);
    if (true == isWorldFlagSet(key)) then
        do return end;
    end
    setWorldFlag(key);

    local countKey = "CoinsCollected_" .. AppStateManager:getGameProgressModule():getCurrentSceneName();
    AppStateManager:getGameProgressModule():setGlobalNumberValue(countKey, getCollectedCoinCount() + 1);
end

-- The number of coins collected in a level in this run. Without a name: the current level.
function getCollectedCoinCount(sceneName)
    sceneName = sceneName or AppStateManager:getGameProgressModule():getCurrentSceneName();
    local globalValue = AppStateManager:getGameProgressModule():getGlobalValue("CoinsCollected_" .. sceneName);
    if (nil == globalValue) then
        return 0;
    end
    return math.floor(globalValue:getValueNumber());
end

---------------------------------------------------------------------------------------------------
-- Inventory across scene changes
--
-- The inventory (MyGUIItemBoxComponent) sits in global.scene, which is loaded again with every scene, so it starts out
-- empty in the next level. What the player carries is therefore kept in the global values (part of the save game,
-- cleared by startNewRun like everything else of a run) and put back into the inventory in connect.
-- The coins are not stored here: their number is the Coins attribute.
---------------------------------------------------------------------------------------------------

-- Every resource of InventoryItemsPrehistoricLax.xml except CoinItem.
INVENTORY_RESOURCE_NAMES =
{
    "ShoesSpeedItem", "ShoesDoubleJumpItem", "ShoesSlideItem", "BirdItem", "FlowerItem", "YellowKeyItem", "RedKeyItem",
    "ClubItem", "ClubStrongItem", "SwordItem", "GearItem", "StoneTabletItem", "SheetMusicItem", "CrystalOrbItem",
    "AnchorItem", "BlackBeltItem", "CrateItem", "PerceptionItem", "DivingGogglesItem", "BuddaItem", "MindfulnessScrollItem",
    "MindfulnessBlueItem", "EnergyTankItem", "InvincibleStarItem", "HelmetLampItem", "BombItem", "BombEmptyItem",
    -- TODO (Content): every new resource of InventoryItemsPrehistoricLax.xml (except CoinItem), else it is lost at the next scene
    -- change. Same name as the resource in the xml. Pattern:
    -- "<My>Item",
};

local function getInventoryKey(resourceName)
    return "Inventory_" .. resourceName;
end

function getRememberedInventoryQuantity(resourceName)
    local value = AppStateManager:getGameProgressModule():getGlobalValue(getInventoryKey(resourceName));
    if (nil == value) then
        return 0;
    end
    return value:getValueNumber();
end

-- Called whenever something is added to the inventory (except coins).
function rememberInventoryItem(resourceName, quantity)
    AppStateManager:getGameProgressModule():setGlobalNumberValue(getInventoryKey(resourceName), getRememberedInventoryQuantity(resourceName) + quantity);
end

-- Puts the coins and every remembered item back into the inventory. Only what is missing is added, so calling it on a
-- filled inventory changes nothing.
function restoreInventory(inventoryComponent, coinCount)
    -- Saves from before 2026-11-23: the golden Buddha was taken (ABILITY_MONK), but never put into the inventory.
    if (true == isWorldFlagSet(ABILITY_MONK) and 0 == getRememberedInventoryQuantity(MONK.inventoryResource)) then
        rememberInventoryItem(MONK.inventoryResource, 1);
    end
    -- Saves from before 2026-11-24: the scrolls of mindfulness were taken, but never put into the inventory. One per taken scroll.
    local scrollLists = { { MONK.scrollResource, MONK.scrollFlags }, { MONK.blueScrollResource, MONK.blueScrollFlags } };
    for i = 1, #scrollLists do
        local taken = 0;
        for k = 1, #scrollLists[i][2] do
            if (true == isSceneFlagSet(scrollLists[i][2][k])) then
                taken = taken + 1;
            end
        end
        local missing = taken - getRememberedInventoryQuantity(scrollLists[i][1]);
        if (missing > 0) then
            rememberInventoryItem(scrollLists[i][1], missing);
        end
    end

    local coinsInInventory = inventoryComponent:getQuantity("CoinItem");
    if (coinsInInventory < coinCount) then
        inventoryComponent:addQuantity("CoinItem", math.floor(coinCount - coinsInInventory));
    elseif (coinsInInventory > coinCount) then
        inventoryComponent:setQuantity("CoinItem", math.floor(coinCount));
    end

    for i = 1, #INVENTORY_RESOURCE_NAMES do
        local resourceName = INVENTORY_RESOURCE_NAMES[i];
        local remembered = getRememberedInventoryQuantity(resourceName);
        local inInventory = inventoryComponent:getQuantity(resourceName);
        if (remembered > inInventory) then
            inventoryComponent:addQuantity(resourceName, math.floor(remembered - inInventory));
        end
    end
end

-- What the player says when he picks up an energy item. Key: TagName of the item.
ENERGY_ITEM_SPEECHES =
{
    Energy = "Oh, I'm starving! What a nice piece of meat!",
    MaxEnergyPlus = "Oh, I feel so much healthier, like I ate Shilajit!",
    LevelUp = "Whoa, I feel so much wiser now! Or at least a lot brighter.",
    GoldSack = "Five hundred coins! I am rich! Rich, I tell you!",
    -- TODO (Content): a sentence for a new energy item TagName. Pattern:
    -- <MyEnergyTagName> = "<What Lax says>",
};

-- Items that are in the scene from the start, but only exist after a boss was defeated.
-- Key: game object NAME of the item, value: the boss.
ITEM_UNLOCKS = { ShoesSpeed = "Pterodactyl", YellowKey = "Mammoth" };
-- TODO (Content): items that appear only after the next bosses. Key: game object NAME of the item, value: TagName of the boss
-- (its profile needs isBoss = true). Pattern: { ShoesSpeed = "Pterodactyl", <MyItemName> = "<MyBossTagName>" };

-- An end boss is an enemy whose profile in EnemyProfiles says 'isBoss = true'. A defeated boss is remembered
-- (setBossDefeated, see onEnemyDead in PrehistoricLax.lua), ends up in the save game and is not there anymore when
-- the level is loaded again. A new boss only needs the flag in its profile, no script has to know its name.
function isBossTagName(tagName)
    local profile = EnemyProfiles[tagName];
    return nil ~= profile and true == profile.isBoss;
end

-- Whether the current scene still has an end boss that has not been defeated. A boss area uses it to decide whether
-- the doors close at all, see BossAreaMechanics.lua.
function isBossAliveInScene()
    local enemies = AppStateManager:getGameObjectController():getGameObjectsFromCategory("Enemy");
    for key, object in pairs(enemies) do
        local enemy = AppStateManager:getGameObjectController():castGameObject(object);
        local tagName = enemy:getTagName();

        if (true == isBossTagName(tagName) and false == isBossDefeated(tagName)) then
            return true;
        end
    end
    return false;
end

-- With the amulet of perception (ABILITY_PERCEPTION) Lax has a feeling about some things, once per visit of the scene, as soon as he
-- comes close (radius in x, height in y around the point of interest). Key: TagName of the point of interest (getInteractionTag).
-- The same lines answer 'Look' at the lightning bolt then, see performAction "lookLevelUp" in PrehistoricLax.lua.
PERCEPTION_HINTS =
{
    radius = 4.0,
    height = 3.0,
    LevelUp =
    {
        "Hm... should I take the lightning bolt already?",
        "Later, when I am stronger, a level needs a lot more experience. Then the bolt is worth much more.",
        "I could mark it on the map and come back later."
    },
    -- TODO (Content): further hints of the amulet. Pattern:
    -- <MyTagName> = { "<First bubble>", "<Second bubble>" },
};

-- Abilities an item grants when it is taken. Key: game object NAME of the item.
ABILITY_SPEED_SHOES = "Ability_SpeedShoes";
-- With the black belt the second attack key does the heavy blow, see startAttack in PrehistoricLax.lua.
ABILITY_BLACK_BELT = "Ability_BlackBelt";
-- The speeds of the player, see applySpeedShoes. Without the shoes he walks with PLAYER_WALK_SPEED. With them the ramp starts
-- there and accelerates up to PLAYER_RUN_SPEED times SPEED_SHOES_FACTOR, while he runs without a break. The big gap in Level4
-- needs that top speed.
-- Attention: formerly read from the PhysicsActiveComponent of the player (Speed / MaxSpeed in global.scene) and remembered in the
-- global values "BaseSpeed" / "BaseMaxSpeed". But this script itself sets MaxSpeed = Speed at runtime (without the shoes), and
-- global.scene got saved with that runtime value (MaxSpeed 5 instead of 8). Top speed 6.5 instead of 10.4: the wind came, the jump
-- over the gap was too short. The global values even went into the save games, so a loaded save kept the wrong speed for good.
PLAYER_WALK_SPEED = 5.0;
PLAYER_RUN_SPEED = 8.0;
-- Jump force of the player (PlayerControllerJumpNRunComponent 'JumpForce'), fixed here like the speeds, never from the scene or from a
-- value read at runtime: on land (and at the surface of the water) PLAYER_JUMP_FORCE, about 3.7 m with gravity 29.9. Under water in a
-- deep pool (feet at least 1 m below the surface, see Water.lua) PLAYER_WATER_JUMP_FORCE: the drag of the water eats most of the jump.
-- Before, Water.lua restored the value it had read when the player came in; read while it was still raised, he kept the high jump.
PLAYER_JUMP_FORCE = 15.0;
-- Enemies whose head-only armor (headOnlyHeight in the profile) is open right now, by game object id: every blow counts. The brachiosaurus
-- opens it while it stands with lowered head after an attack (RecoverState in Brachiosaurus.lua): its collision boxes do not follow the
-- animation, the head box stays up while the head is down. Read in WeaponStick.lua (isBlockedByHeadOnly).
ENEMY_HEAD_OPEN = ENEMY_HEAD_OPEN or {};
-- Enemies that can not be hurt at all right now, by game object id: every blow is blocked (dull sound, no damage). The heads of the boss of
-- Level35 while they are below the floor (BrachioBoss.lua): the cudgel could reach the top of a hidden head through the hole. Read in
-- WeaponStick.lua (damageEnemy).
ENEMY_SHIELDED = ENEMY_SHIELDED or {};
-- Enemies that guard right now, by game object id: a blow from the front is blocked like by frontArmor in the profile, from behind it hits.
-- The mandrill on the hill in its duel (Mandrill2.lua). Read in WeaponStick.lua (isBlockedByFrontArmor).
ENEMY_FRONT_GUARD = ENEMY_FRONT_GUARD or {};
PLAYER_WATER_JUMP_FORCE = 22.5;
-- Gravity of the player (y, m/s^2) out of the water. The water (Water.lua) lowers it in pools and waterfalls and sets it back to this
-- value, not to one read at runtime (lower gravity = higher jump).
PLAYER_GRAVITY_Y = -29.9;
SPEED_SHOES_FACTOR = 1.3;
-- Seconds of running without a break, until the top speed is reached (the wind starts then).
SPEED_SHOES_RAMP_TIME = 2.0;
-- With the crate from the treasure chest of Level10 the player can lift, carry and throw objects (category Object), see CARRY.
ABILITY_CARRY = "Ability_Carry";
-- With the amulet of perception (Level17) the player senses who hunts him: every velociraptor draws its path (AiNavChaseComponent2D
-- setDrawPath), see connect in Velociraptor.lua. And only with it he sees the energy bars of the enemies and bosses, see canSeeEnemyEnergy.
ABILITY_PERCEPTION = "Ability_Perception";

-- true: the energy bar of a hit enemy (ValueBarComponent, showEnergyBar in every enemy script) may be shown. Only with the amulet of
-- perception, before that the player has to guess how much an enemy can still take.
function canSeeEnemyEnergy()
    return true == isWorldFlagSet(ABILITY_PERCEPTION);
end
-- With the golden Buddha from the shack of Level27 Lax becomes a monk: ducking and holding still heals, see MONK.
ABILITY_MONK = "Ability_Monk";
-- Only with the strong cudgel the player can smash a HeavyBrick (category HeavyBrick, e.g. Level2), see onKinematicContact in WeaponStick.lua.
-- Without it the blow only bounces off.
ABILITY_STRONG_CUDGEL = "Ability_StrongCudgel";
ITEM_ABILITIES = { ShoesSpeed = ABILITY_SPEED_SHOES, BlackBelt = ABILITY_BLACK_BELT, CrateItem = ABILITY_CARRY, Perception = ABILITY_PERCEPTION,
                   Buddha = ABILITY_MONK, StrongCudgel = ABILITY_STRONG_CUDGEL, ShoesSlide = ABILITY_CAN_SLIDE };

-- The monk (ABILITY_MONK, the golden Buddha of Level27, game object NAME "Buddha", TagName Buddha, taken with 'Take'): as long as the
-- player ducks (holds down) and stays like that, every 'interval' seconds he gets 'heal' energy back - but only 'healPerLevel' energy
-- per visit of a level. In addition at most 'healPerLevel' energy within 'lockTime' seconds of play, wherever: otherwise he could
-- simply run back and forth between two levels and fill up again and again. The time counts from the first heal of such a window. Each point rises as a golden "+1" above his head (the ParticleFxComponent "MonkPlusOne" of the player in global.scene)
-- and fades out, and at each point Lax lights up once (emissive colour of his DatablockPbsComponent), so one sees that he charges.
-- So he can flee from death again and again, if he finds a quiet moment. See updateMonk in PrehistoricLax.lua.
--   particleName: that ParticleFxComponent. Height, rise, size and fade are in the template MonkPlusOne (Particles.particle2), the start
--   height is its OffsetPosition in global.scene.
--   flashColor: emissive r, g, b at the start of the glow, flashTime: seconds the glow needs to fade back to his normal emissive colour.
MONK =
{
    itemName = "Buddha",
    -- Meditating needs calm: the player stands still (speed below calmSpeed), no living enemy within calmEnemyDistance (also not the one he
    -- stands on), and calmTime seconds since his last blow or the last hit he took (interruptMonk in PrehistoricLax.lua).
    calmSpeed = 0.3,
    calmEnemyDistance = 5.0,
    calmTime = 3.0,
    -- The resource of InventoryItemsPrehistoricLax.xml (sic, without the h), see takeEnergyItem in PrehistoricLax.lua.
    inventoryResource = "BuddaItem",
    -- Seconds he has to stay ducked (and calm) before the meditation starts, then one heal every 'interval' seconds.
    startTime = 5.0,
    interval = 1.0,
    heal = 1,
    healPerLevel = 20,
    -- Seconds of play (5 minutes) until the next 'healPerLevel' can be healed, see above.
    lockTime = 300,
    -- The ParticleFxComponent of the player that lets a golden "+1" rise per healed point (template MonkPlusOne, Particles.particle2).
    particleName = "MonkPlusOne",
    flashColor = { 0.3, 0.9, 0.2 },
    flashTime = 0.45,
    -- Taking the Buddha.
    takenLines =
    {
        "The golden one... he is smiling at me.",
        "I feel so calm. So light. I think I just became a monk.",
        "If I bow down and stay like that, I get my strength back. One breath at a time."
    },
    -- Said at the first heal of each visit of a scene.
    meditateLine = "Ommmm... I am one with the universe. And with the dust on the floor.",
    -- Said once per visit, when he meditates after healing 'healPerLevel' in this level.
    -- No number in it: the scrolls of mindfulness (below) make the budget bigger than twenty.
    fullLine = "My breaths are used up here, my inner peace is spent. Somewhere else, in a few minutes, it will flow again.",
    -- Said once per visit, when the 'lockTime' window is used up (e.g. right after a level change).
    lockedLine = "My inner peace is still exhausted. It needs a few minutes to flow again.",
    -- The scrolls of mindfulness (TagName Mindfulness, taken with 'Take' like the meat, then gone; e.g. Level31 behind the HeavyBricks).
    -- Every scroll found raises healPerLevel (per visit and per lockTime window) by scrollBonus for good, see getMonkHealBudget. Only a
    -- monk can take one (ABILITY_MONK), see performAction "takeMindfulness" in PrehistoricLax.lua.
    -- scrollFlags: the flags of all scrolls (Item_<scene>_<game object name>, see makeItemFlagKey). A new scroll needs its flag here.
    scrollBonus = 10,
    scrollFlags = { "Item_Level31_Item_Level31_Mindfulness_0", "Item_Level34_Item_Level34_Mindfulness_0" },
    -- Taking a scroll as a monk.
    scrollTakenLines =
    {
        "A scroll about mindfulness. 'Breathe in. Feel your toes. Breathe out.'",
        "Toes: present. Belly: hungry. Mind: wide awake. My inner peace just got ten breaths deeper."
    },
    -- Without the Buddha Lax does not want it.
    scrollRefusedLines =
    {
        "Something about a 'body scan' is written on it. What am I supposed to do with that?",
        "My body is fine just the way it is! The only thing I scan for is meat."
    },
    -- Inventory resources of the scrolls (InventoryItemsPrehistoricLax.xml): only there to show what they do, the flags count.
    scrollResource = "MindfulnessScrollItem",
    blueScrollResource = "MindfulnessBlueItem",
    -- The blue scroll of mindfulness (TagName MindfulnessBlue, e.g. Level33). Only a monk takes it, like the other scrolls. With it the
    -- used up inner peace flows back in the SAME level: refillTime seconds of play after the budget is used up (in this level or in the
    -- lockTime window), the budget is full again, see updateMonk in PrehistoricLax.lua. Again and again.
    blueScrollFlags = { "Item_Level33_Item_Level33_MindfulnessBlue_0" },
    refillTime = 120,
    blueScrollTakenLines =
    {
        "A blue scroll. 'Inner peace is no stone. It flows back like water.'",
        "So when my inner peace is used up, I just wait two minutes and it comes back. Right here!"
    },
    -- Said when the inner peace flowed back (blue scroll).
    refillLine = "Ahh... my inner peace has flowed back. Ommmm again!",
    -- The bar top left (MindfulnessWindow in global.scene) while he meditates: what is left of the budget. Refilling with the blue scroll,
    -- it fills up again until the inner peace is back. barShowTime: seconds the bar stays after he stood up.
    barCaption = "Mindfulness",
    barRefillCaption = "Recharging",
    barShowTime = 2.0,
    -- The round clock next to the bar (MyGuiSpriteComponent of the MainGameObject in global.scene, image SpriteRevealSpinner12x3x128.png,
    -- 12 x 3 tiles of 128 px, Speed 0). Up while he has to wait until he can recharge again (lockTime window, or the refill of the blue
    -- scroll): full at the start, it empties clockwise and is gone when he can meditate again, see updateMonkSpinner in PrehistoricLax.lua.
    -- spinnerFrames: only used while the image is not loaded yet (the component knows the real number).
    spinnerName = "MindfulnessSpinner",
    spinnerFrames = 36
};

-- true when the flag of another scene is set, written like in LEVEL_MYSTERIES / MONK.scrollFlags ("Item_Level34_<game object name>").
-- Attention: makeWorldFlagKey builds the stored key with getCurrentSceneName, i.e. with project and ending
-- ("Item_PrehistoricLax/Level34.scene_<game object name>", see toStoredFlagKey below). So the plain flag of a scroll was never set and
-- the scroll did nothing (Level34 scroll taken, still only 20 points). All spellings are checked, so it works in the
-- editor too, where the scene may be loaded without an ExitComponent.
function isSceneFlagSet(flag)
    if (true == isWorldFlagSet(flag)) then
        return true;
    end
    local kind, sceneName, rest = string.match(flag, "^([^_]+)_([^_/]+)_(.+)$");
    if (nil == kind) then
        return false;
    end
    local currentSceneName = AppStateManager:getGameProgressModule():getCurrentSceneName() or "";
    local prefixes = { "", string.match(currentSceneName, "^(.*/)[^/]*$") or "", "PrehistoricLax/" };
    local suffixes = { "", ".scene" };
    for i = 1, #prefixes do
        for k = 1, #suffixes do
            if (true == isWorldFlagSet(kind .. "_" .. prefixes[i] .. sceneName .. suffixes[k] .. "_" .. rest)) then
                return true;
            end
        end
    end
    return false;
end

-- The energy the monk can heal per visit of a level (and per MONK.lockTime window): MONK.healPerLevel plus MONK.scrollBonus for every
-- scroll of mindfulness that was found.
function getMonkHealBudget()
    local budget = MONK.healPerLevel;
    for i = 1, #MONK.scrollFlags do
        if (true == isSceneFlagSet(MONK.scrollFlags[i])) then
            budget = budget + MONK.scrollBonus;
        end
    end
    return budget;
end

-- true, when a blue scroll of mindfulness was found: the used up budget flows back in the same level after MONK.refillTime.
function hasMonkRefill()
    for i = 1, #MONK.blueScrollFlags do
        if (true == isSceneFlagSet(MONK.blueScrollFlags[i])) then
            return true;
        end
    end
    return false;
end
-- With the fire talisman the lava (LAVA_TAG_NAME) does not burn any more, see updateLavaContact in PrehistoricLax.lua.
ABILITY_FIRE_TALISMAN = "Ability_FireTalisman";
-- TODO (Feature): the fire talisman. An item that grants ABILITY_FIRE_TALISMAN (entry in ITEM_ABILITIES, resource in the inventory xml).
-- Until then the lava always burns.
-- The strong club: the reward of the boss of Level35 (game object NAME "StrongCudgel" on the pedestal under the waterfall, inventory resource
-- ClubStrongItem, ITEM_ABILITIES). Taken once: the player's strength + strengthBonus for good (takeItem in PrehistoricLax.lua). With it
-- the stick is scale times bigger (a little more reach, see WeaponStick.lua) and smashes HeavyBricks.
STRONG_CUDGEL =
{
    itemName = "StrongCudgel",
    strengthBonus = 20,
    scale = 1.1
};
-- TODO (Content): abilities of the next items (e.g. ShoesDoubleJumpItem is in the inventory xml, but grants nothing yet; ShoesSlide
-- from the wheel riddle of Level40 grants ABILITY_CAN_SLIDE, see applyAbilities). Key: game object NAME of the item. Pattern:
-- ABILITY_DOUBLE_JUMP = "Ability_DoubleJump";
-- ITEM_ABILITIES = { ShoesSpeed = ABILITY_SPEED_SHOES, BlackBelt = ABILITY_BLACK_BELT, ShoesSlide = ABILITY_CAN_SLIDE, ShoesDoubleJump = ABILITY_DOUBLE_JUMP };

---------------------------------------------------------------------------------------------------
-- Test loadouts: testing a level in NOWA-Design with what a player really has there.
--
-- A test run in the editor starts in the opened scene, without a save game (NOWA-Design clears the global values at every start). Without
-- a loadout the player gets EDITOR_TEST_ENERGY / EDITOR_TEST_STRENGTH and an empty bag. With a loadout for the scene he starts with the
-- level, attributes, items, abilities and life items of a player who has played up to there - no save point is needed for it, and nothing
-- has to be taken out of the levels later. Only in the editor: in the real game this table is never read.
--
--   key:   the scene name (as getCurrentSceneName gives it, e.g. Level7)
--   Level, Strength, Coins, Experience, KilledEnemies ...: start values of the attributes (PLAYER_ATTRIBUTE_NAMES). What is missing
--          comes from the player level: Strength from PLAYER_START_VALUES plus STRENGTH_PER_LEVEL per level, Experience is the total
--          at the start of the level, Ascension from getTotalExperienceForLevel, Energy is always full (getMaxEnergy). Experience counts
--          in total (all levels together). Set Energy = EDITOR_TEST_ENERGY to test without dying.
--   lifeItems: how many 'MaxEnergyPlus' items (hearts) were taken before, each adds MAX_ENERGY_PLUS_AMOUNT max energy
--   maxEnergy: instead of lifeItems, the max energy directly (the energy starts full with it)
--   items:     inventory resources with their quantity (names as in INVENTORY_RESOURCE_NAMES)
--   abilities: world flags of the abilities (ABILITY_SPEED_SHOES, ABILITY_BLACK_BELT, ABILITY_CAN_SLIDE, ...)
-- A scene that is not listed starts as before (1000 energy, strength 50, empty bag).
---------------------------------------------------------------------------------------------------
EDITOR_TEST_LOADOUTS =
{
    Level7 =
    {
        Strength = 50,
        maxEnergy = 200,
        items = { ShoesSpeedItem = 1 },
        abilities = { ABILITY_SPEED_SHOES }
    },
    -- The mammoth fight with roughly the strength the player has there (about 8 blows for the 250 energy).
    Level11 =
    {
        Strength = 30,
        maxEnergy = 200,
        items = { ShoesSpeedItem = 1 },
        abilities = { ABILITY_SPEED_SHOES }
    },
    -- The pyramid: with the crystal and the coin in the bag, see PYRAMID_PUZZLES.
    LevelX1 =
    {
        Strength = 50,
        maxEnergy = 200,
        items = { ShoesSpeedItem = 1, CrystalOrbItem = 1, GearItem = 1 },
        abilities = { ABILITY_SPEED_SHOES }
    },
    -- The two sabertooth cats.
    Level28 =
    {
        Strength = 50,
        maxEnergy = 250,
        items = { ShoesSpeedItem = 1 },
        abilities = { ABILITY_SPEED_SHOES }
    },
    -- The boss of the canyon with roughly what the player has there.
    Level35 =
    {
        Level = 12,
        Strength = 60,
        maxEnergy = 350,
        items = { ShoesSpeedItem = 1, BlackBeltItem = 1, PerceptionItem = 1 },
        abilities = { ABILITY_SPEED_SHOES, ABILITY_BLACK_BELT, ABILITY_PERCEPTION }
    },
    -- TODO (Content): a loadout for every level that is tested on its own. Pattern:
    -- <MySceneName> =
    -- {
    --     Level = <player level>,
    --     Coins = <coins>,
    --     lifeItems = <hearts taken before>,
    --     items = { <My>Item = 1 },
    --     abilities = { ABILITY_<MY_ABILITY> }
    -- },
};

EDITOR_TEST_LOADOUT_KEY = "EditorTestLoadout";

-- true, while the editor test run started with a loadout. A global value, so it survives the scene changes of the test run and is
-- cleared by NOWA-Design at the next start.
function isEditorTestLoadoutActive()
    local value = AppStateManager:getGameProgressModule():getGlobalValue(EDITOR_TEST_LOADOUT_KEY);
    return nil ~= value and value:getValueNumber() > 0;
end

-- Puts the items, abilities and life items of the loadout of the current scene into the global values, before restoreInventory and
-- applyAbilities read them. Returns the loadout, or nil if the scene has none.
function applyEditorTestLoadout()
    local gameProgressModule = AppStateManager:getGameProgressModule();
    local sceneName = gameProgressModule:getCurrentSceneName() or "";
    local loadout = EDITOR_TEST_LOADOUTS[sceneName];
    if (nil == loadout) then
        return nil;
    end

    gameProgressModule:setGlobalNumberValue(EDITOR_TEST_LOADOUT_KEY, 1);

    if (nil ~= loadout.items) then
        for resourceName, quantity in pairs(loadout.items) do
            rememberInventoryItem(resourceName, quantity);
        end
    end

    if (nil ~= loadout.abilities) then
        for i = 1, #loadout.abilities do
            setWorldFlag(loadout.abilities[i]);
        end
    end

    if (nil ~= loadout.lifeItems and loadout.lifeItems > 0) then
        addMaxEnergyBonus(loadout.lifeItems * MAX_ENERGY_PLUS_AMOUNT);
    end

    -- The max energy directly: the bonus is whatever is missing to it at the player level of the loadout.
    if (nil ~= loadout.maxEnergy) then
        local missing = loadout.maxEnergy - getMaxEnergy(loadout.Level or 1);
        if (missing > 0) then
            addMaxEnergyBonus(missing);
        end
    end

    log("[PrehistoricLax] Editor test loadout of " .. sceneName .. " applied.");
    return loadout;
end

-- The start value of one attribute with a loadout, see EDITOR_TEST_LOADOUTS.
function getEditorTestLoadoutValue(loadout, attributeName)
    if (nil ~= loadout[attributeName]) then
        return loadout[attributeName];
    end

    local level = loadout.Level or 1;
    if ("Energy" == attributeName) then
        return getMaxEnergy(level);
    elseif ("Strength" == attributeName) then
        return PLAYER_START_VALUES.Strength + (level - 1) * STRENGTH_PER_LEVEL;
    elseif ("Experience" == attributeName) then
        return getTotalExperienceForLevel(level - 1);
    elseif ("Ascension" == attributeName) then
        return getTotalExperienceForLevel(level);
    end
    return PLAYER_START_VALUES[attributeName];
end
-- What the ability then does has to be coded where it is read (isWorldFlagSet(ABILITY_DOUBLE_JUMP)).

-- What the player says when he takes an item. Key: game object NAME of the item, value: the captions, shown one after
-- another in his speech bubble. Items that are not in here only get "Got it.".
ITEM_PICKUP_SPEECHES =
{
    ShoesSpeed =
    {
        "Lightning boots! My toes are tingling already.",
        "The longer I run without stopping, the faster I get, until I reach top speed.",
        "And at top speed I can jump much further!"
    },
    BlackBelt =
    {
        "A black belt! Now I am surely as good as a real kung fu master!",
        "Tap {ACTION} for the heavy kick: it throws enemies away, but my leg needs a while to recover.",
        "{ATTACK_2} is the light kick: it stuns an enemy for a moment."
    },
    YellowKey =
    {
        "The yellow key! That big hairy fellow guarded it well.",
        "Somewhere there must be a yellow door that fits."
    },
    RedKey =
    {
        "The red key! Those two kitties were no fun at all.",
        "Now there must be a red lock somewhere. Ah, right next to me."
    },
    Perception =
    {
        "An amulet with an eye. It is looking right at me...",
        "Whoa, I feel it! Now I sense when somebody is hunting me. I even see which way they come!"
    },
    DivingGoggles =
    {
        "Diving goggles! With a rubber strap and everything.",
        "With 'Use' I put them on and take them off again. With them on, I can stay under water as long as I want."
    },
    SheetMusic =
    {
        "Sheet music! Notes on a real page.",
        "I wonder what this is good for, better I keep it..."
    },
    StrongCudgel =
    {
        "A spiked club! Heavy... but it feels just right in my hand.",
        "I am much stronger with it. And it reaches a little further.",
        "Now those hard bricks will crumble. I remember some walls that laughed at my old stick!"
    },
    CrateItem =
    {
        "A little wooden crate. Funny treasure. But wait... it is made for my hands!",
        "Now I can lift crates and barrels with 'Use' and carry them around.",
        "The action button throws them at enemies. Holding up while throwing sends them high into the air.",
        "And 'Use' with nothing in front of me puts it down again."
    },
    -- The slide shoes from Agathe's wheel riddle (Level40), ABILITY_CAN_SLIDE, see SLIDE_SHOES.
    ShoesSlide =
    {
        "Now I can slide! And maybe also slide away some enemies, haha!",
        "When I duck on a slope, I slide down.",
        "And whoever stands in my way at full speed gets mowed down."
    },
    -- Level42: the lucky star hidden inside the wooden wall SM_PROP_wall_wood_0 (InvincibleStarItem, like the one from Emma's shop).
    LuckyStar_Level42 =
    {
        "A lucky star! Who hides something like that inside a wooden wall?",
        "Use it, and nothing can hurt me for a while."
    },
    -- TODO (Content): captions for the next items (game object NAME). Without an entry Lax only says "Got it.". Pattern:
    -- <MyItemName> =
    -- {
    --     "<First bubble>",
    --     "<Second bubble>"
    -- },
};

function makeItemFlagKey(itemGameObject)
    return "Item_" .. makeWorldFlagKey(itemGameObject);
end

function isItemTaken(itemGameObject)
    return true == isWorldStateActive() and true == isWorldFlagSet(makeItemFlagKey(itemGameObject));
end

-- Remembers a taken item and switches on the ability it grants.
function setItemTaken(itemGameObject)
    local ability = ITEM_ABILITIES[itemGameObject:getName()];
    if (nil ~= ability) then
        setWorldFlag(ability);
    end

    if (true ~= RESPAWNING_PICKUP_TAGS[itemGameObject:getTagName()]) then
        setWorldFlag(makeItemFlagKey(itemGameObject));
    end

    -- The item may have been the last mystery of the level, see LEVEL_MYSTERIES.
    updateLevelMysteries();
end

-- Mysteries: a level counts as solved on the exploration map (green border and 'All Mysteries Solved' in the legend), as soon as
-- every world flag listed for it is set. Key: scene name, value: the world flags, e.g. taken items (makeItemFlagKey: "Item_<Scene>_<Name>"),
-- always with the plain scene name (Level5, not PrehistoricLax/Level5.scene), see toStoredFlagKey,
-- pulled levers (makeLeverFlagKey: "Lever_<Scene>_<Name>"), bosses ("Boss_<Name>") or opened key locks ("Lock_<Scene>_<Name>" for one
-- lock or door, "Lock_<Scene>_Any" for any lock of the scene, see setLockOpened).
-- Rule: every meat (TagName Energy) and every heart (TagName MaxEnergyPlus) of a level belongs in here, plus what guards them.
-- Attention: the flag uses the game object NAME exactly, e.g. the heart of Level12 is called "Item_Level12_Life_0" in the scene.
LEVEL_MYSTERIES =
{
    -- The meat and the heart
    Level2 = { "Item_Level2_Meat1_0", "Item_Level2_Life_0" },
    -- The chicken leg and the crumble wall to the secret level LevelS1
    Level3 = { "Item_Level3_Meat_0", "Crumble_Level3_Frame Block_2" },
    -- The sheet music for the piano
    LevelS1 = { "Item_LevelS1_SheetMusic" },
    -- The meat
    Level4 = { "Item_Level4_Meat1_0" },
    -- The pterodactyl defeated and the speed shoes on the pedestal taken
    Level5 = { "Boss_Pterodactyl", "Item_Level5_ShoesSpeed" },
    -- The yellow door (Door_Yellow_0, the way to Level13) opened and the heart. TODO (Content): the meat of Level6 is not in the scene
    -- yet - add "Item_Level6_<MeatName>" here once it is.
    Level6 = { "Lock_Level6_Any", "Item_Level6_Life_1" },
    -- The red door (Lock_Level7_Red, needs the red key of Level28) opened and the heart
    Level7 = { "Lock_Level7_Any", "Item_Level7_Life_0" },
    -- The meat
    Level8 = { "Item_Level8_Meat1_0" },
    -- The yellow door opened and both pieces of meat
    Level9 = { "Lock_Level9_Any", "Item_Level9_Meat1_0" },
    -- The yellow door opened, the treasure chest opened (code of the mirror in Level8), carrying unlocked (the crate in the chest)
    -- and the meat. The opened chest implies the found geocache.
    Level10 = { "Lock_Level10_Any", "Geocache_Level10_Opened", "Ability_Carry", "Item_Level10_Meat1_2" },
    -- The mammoth defeated and the yellow key on the pedestal behind it taken
    Level11 = { "Boss_Mammoth", "Item_Level11_YellowKey" },
    -- The heart (the game object is called Item_Level12_Life_0) and Emma's song played on the piano (PIANO.ducklings, Level27)
    Level12 = { "Item_Level12_Item_Level12_Life_0", "Piano_Ducklings" },
    -- Both pieces of meat
    Level13 = { "Item_Level13_Meat1_0", "Item_Level13_Meat_1" },
    -- The heart in the secret chamber and the smashed wall on the left (Frame Block_6, the way to Level17)
    Level14 = { "Item_Level14_Life_1", "Crumble_Level14_Frame Block_6", "Item_Level14_Meat1_0" },
    Level15 = { "Lock_Level15_Any", "Item_Level15_Life_0", "Item_Level15_Meat1_0" },
    Level16 = { "Item_Level16_Meat1_0" },
    -- The amulet of perception in the coin room (instead of the heart)
    Level17 = { "Item_Level17_Perception" },
    Level18 = { "Item_Level18_Meat1_0" },
    Level21 = { "Item_Level21_BoldLightningBolt_0_0" },
    -- The chicken leg on the top right ledge
    Level22 = { "Item_Level22_Meat1_0" },
    -- Both chicken legs (top left ledge, bottom left above the stairs)
    Level23 = { "Item_Level23_Life_1", "Item_Level23_Meat1_0" },
    -- The smashed crumble wall on the left (Frame Block_2, the way to the secret LevelS2)
    Level24 = { "Crumble_Level24_Frame Block_2" },
    -- The diving goggles on the pedestal of the secret level
    LevelS2 = { "Item_LevelS2_DivingGoggles" },
    -- The red trapdoor in the ceiling, the heart behind the spikes, the lightning bolt at the bottom of the pool, the chicken leg in the
    -- back tunnel and the crumble wall to the tunnel
    Level25 = { "Lock_Level25_Any", "Item_Level25_Life_0", "Item_Level25_LightningBolt_0", "Item_Level25_Meat1_0",
                "Crumble_Level25_Crumble Block_2" },
    -- The heart on the ledge top left (only with the double jump)
    Level26 = { "Item_Level26_Life_0" },
    -- The piano riddle solved (F E E D unlocks the shack), the golden Buddha taken and the lightning bolt of Emma's song taken
    Level27 = { "Piano_Solved", "Item_Level27_Buddha", "Item_Level27_PianoBolt" },
    -- Both sabertooth cats defeated, the red key taken and the red door to Level29 opened
    Level28 = { "Boss_Sabertooth", "Boss_Sabertooth2", "Item_Level28_RedKey", "Lock_Level28_Any" },
    -- A key lock of Level29 opened from this side (e.g. the red trapdoor in the floor of the dry room at the top)
    Level29 = { "Lock_Level29_Any" },
    -- The two chicken legs of the canyon: on the left rock top and on the ledge top right
    Level30 = { "Item_Level30_Meat1_0", "Item_Level30_Meat1_1" },
    -- The heart in the hidden passage above the ceiling spikes (top left) and the chicken leg in the water maze behind the HeavyBrick
    -- wall (needs the strong club). The game objects are called Item_Level31_Life_0 / Item_Level31_Meat1_0, the flag is built from
    -- that name (like Level12).
    Level31 = { "Item_Level31_Item_Level31_Life_0", "Item_Level31_Item_Level31_Mindfulness_0" },
    -- The labyrinth in the fog: the heart at the bottom left, the blue scroll of mindfulness (only a monk takes it) and the chicken leg in
    -- the middle right.
    Level33 = { "Item_Level33_Item_Level33_Life_0", "Item_Level33_Item_Level33_MindfulnessBlue_0", "Item_Level33_Item_Level33_Meat1_0" },
    -- The long corridors: the chicken leg in the corridor with the rotating stones and the scroll of mindfulness top left in the hidden
    -- passage behind the HeavyBrick (needs the strong club, only a monk takes it).
    Level34 = { "Item_Level34_Item_Level34_Meat1_0", "Item_Level34_Item_Level34_Mindfulness_0" },
    -- The boss of the canyon (all three brachiosaurs), the strong club on the pedestal under the waterfall and the chicken leg at the
    -- end of the entrance corridor top right.
    Level35 = { "Boss_BrachioBoss", "Boss_BrachioBoss2", "Boss_BrachioBoss3", "Item_Level35_StrongCudgel", "Item_Level35_Item_Level35_Meat1_0" },
    -- The meat in the pocket far left, the gold sack at the left end of the secret tunnel and the heart behind the lower HeavyBrick.
    Level36 = { "Item_Level36_Item_Level36_Meat1_0", "Item_Level36_Item_Level36_GoldSack_0", "Item_Level36_Item_Level36_Life_0" },
    -- The flowers for Agathe (Level36) in the room behind the dark door, right of the middle hall.
    Level37 = { "Item_Level37_Flowers" },
    -- The jungle: the chicken leg on the small platform at the left wall and the light brought back at Luizius' machine.
    Level39 = { "Item_Level39_Item_Level39_Meat1_0", "Level39_LightRestored" },
    -- The ice shaft: the chicken leg at the bottom left (end of the ice slides).
    Level41 = { "Item_Level41_Item_Level41_Meat1_0" },
    -- TODO (Content): the mysteries of the other levels (Level1, Level7 have no meat or heart yet, Level14, ...). A level without an
    -- entry is never shown as solved. The flags are built from the game object NAME in the scene. Patterns:
    -- Level4 = { "Item_Level4_<ItemName>" },                                      -- one taken item
    -- Level6 = { "Item_Level6_<ItemName>", "Lever_Level6_<LeverName>" },          -- item AND lever, all must be set
    -- Level7 = { "Boss_<BossTagName>" },                                          -- a defeated boss
    -- Any other world flag works too, e.g. a cutscene flag ("BehindTheScenes_Level5") or a first encounter ("FirstEncounter_Rhino").
    -- Attention: only taking an item checks the mysteries (setItemTaken). If a level is solved by a lever or a boss alone, call
    -- updateLevelMysteries() after setLeverPulled / setBossDefeated as well.
};

-- Attention: the flags of LEVEL_MYSTERIES are written with the plain scene name ("Item_Level5_ShoesSpeed"), but getCurrentSceneName
-- gives the scene as the ExitComponent registers it, with project and ending ("PrehistoricLax/Level5.scene"). makeWorldFlagKey
-- builds its keys with that, so the stored flag is "Item_PrehistoricLax/Level5.scene_ShoesSpeed" and the mystery was never solved.
-- Here the plain scene name in the flag is replaced by the full one. Flags without the scene name (bosses) stay as they are.
local function toStoredFlagKey(flag, sceneName)
    local marker = "_" .. sceneName .. "_";
    local first, last = string.find(flag, marker, 1, true);
    if (nil == first) then
        return flag;
    end

    local currentSceneName = AppStateManager:getGameProgressModule():getCurrentSceneName() or "";
    -- "PrehistoricLax/" and ".scene" of the current scene, both scenes belong to the same project.
    local prefix = string.match(currentSceneName, "^(.*/)[^/]*$") or "";
    local suffix = "";
    if (nil ~= string.find(currentSceneName, ".scene", 1, true)) then
        suffix = ".scene";
    end

    return string.sub(flag, 1, first) .. prefix .. sceneName .. suffix .. string.sub(flag, last);
end

local function isMysteryFlagSet(flag, sceneName)
    return true == isWorldFlagSet(flag) or true == isWorldFlagSet(toStoredFlagKey(flag, sceneName));
end

function areLevelMysteriesSolved(sceneName)
    local flags = LEVEL_MYSTERIES[sceneName];
    if (nil == flags or 0 == #flags) then
        return false;
    end

    for i = 1, #flags do
        if (false == isMysteryFlagSet(flags[i], sceneName)) then
            return false;
        end
    end
    return true;
end

-- Marks every level whose mysteries are all solved on the map. Called when an item was taken (setItemTaken) and in connect of
-- MainGameObject.lua, so a loaded save game shows them too. The world flags decide, the map only shows it.
function updateLevelMysteries()
    local mainGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(MAIN_GAMEOBJECT_ID);
    if (nil == mainGameObject) then
        do return end;
    end

    local explorationMap = mainGameObject:getExplorationMapComponent();
    if (nil == explorationMap) then
        do return end;
    end

    for sceneName, flags in pairs(LEVEL_MYSTERIES) do
        -- Only once: setSceneCompleted builds the map again.
        if (true == areLevelMysteriesSolved(sceneName) and false == explorationMap:isSceneCompleted(sceneName)) then
            explorationMap:setSceneCompleted(sceneName, true);
        end
    end
end

-- Geocaches: optional treasures. Not needed to finish the game, they only make the player stronger (later, when the chest is
-- opened). A riddle somewhere gives a cell on the exploration map. As soon as the player sets an own marker (any label) in
-- that cell, the cache counts as found (world flag, so it is saved) and its objects appear in its scene.
--   key:          the plain scene name the cache is in
--   flag:         world flag, set when found. Also listed in LEVEL_MYSTERIES, so the level gets its green border.
--   x, y, z:      a position inside the cell the marker must be set in. The cell is computed by the map itself
--                 (getSceneCellOfPosition), so the size of the cells and of the scene can change without touching this.
--   objects:      game object NAMES of the cache. They have HideOnConnect true and Collidable false in the scene and are
--                 shown and made collidable here.
--   soundObject:  its first SimpleSoundComponent is played when the cache is found (not when the scene is entered again).
--   glitterName:  the ParticleFxComponent with this name on soundObject is started. Optional.
--   code:         the digits of the code lock (VirtualNumpadComponent on the chest, 'Use'). Optional, without it the cache is only found.
--   openedFlag:   world flag, set when the right code was entered. The chest then stays open, also when the scene is entered again.
--   lid:          game object NAME of the lid, its JointHingeActuatorComponent turns to lidOpenAngle at lidOpenRate.
--   item:         game object NAME of the treasure in the chest (HideOnConnect true). It appears when the chest is opened and is taken
--                 like every item ('Take'), see ITEM_ABILITIES.
-- Level10, part 2: the code is the number of the mirror in Level8 (921). The yellow key is needed to get to the chest.
-- Level10: the riddle of Agathe with the three numbers of the mirror in Level4 (MirrorNumbers, "734"):
--   7 + 3 = 10 -> Level10, 4 - 3 = 1 -> first column from the left, 7 - 2 * 3 = 1 -> first row from the bottom.
GEOCACHES =
{
    Level10 =
    {
        flag = "Geocache_Level10",
        x = 3.5, y = 7.1, z = -7,
        objects = { "Treasure", "TreasureTop" },
        soundObject = "Treasure",
        glitterName = "Glitter",
        code = "921",
        openedFlag = "Geocache_Level10_Opened",
        lid = "TreasureTop",
        lidOpenAngle = 90,
        lidOpenRate = 60,
        item = "CrateItem",
    },
    -- TODO (Content): further geocaches. The objects need HideOnConnect true and Collidable false in the scene, and the flag
    -- belongs into LEVEL_MYSTERIES of that scene too. Pattern:
    -- Level12 = { flag = "Geocache_Level12", x = 10, y = 5, z = -7, objects = { "<MyChest>" }, soundObject = "<MyChest>" },
};

function isGeocacheFound(sceneName)
    local geocache = GEOCACHES[sceneName];
    return nil ~= geocache and true == isWorldFlagSet(geocache.flag);
end

function isGeocacheOpened(sceneName)
    local geocache = GEOCACHES[sceneName];
    return nil ~= geocache and nil ~= geocache.openedFlag and true == isWorldFlagSet(geocache.openedFlag);
end

-- Lid turn rate when the scene is entered with an already opened chest: it is simply open.
GEOCACHE_LID_INSTANT_RATE = 10000;

-- The objects of a geocache are hidden (HideOnConnect) until the cache is found resp. the chest is opened, but they are in the
-- scene and therefore points of interest. While hidden, the verbs must not find them (PrehistoricLax.lua, getPointOfInterestDistance).
function isGeocacheObjectHidden(objectName)
    local geocache = GEOCACHES[Core:getSceneName()];
    if (nil == geocache) then
        return false;
    end

    if (nil ~= geocache.item and objectName == geocache.item) then
        return false == isGeocacheOpened(Core:getSceneName());
    end

    for i = 1, #geocache.objects do
        if (objectName == geocache.objects[i]) then
            return false == isWorldFlagSet(geocache.flag);
        end
    end
    return false;
end

-- Turns the lid open. instant: when the scene is entered again, the chest is open at once.
function openGeocacheLid(geocache, instant)
    if (nil == geocache.lid) then
        do return end;
    end

    local lid = AppStateManager:getGameObjectController():getGameObjectFromName(geocache.lid);
    if (nil == lid) then
        do return end;
    end

    local hinge = lid:getJointHingeActuatorComponent();
    if (nil == hinge) then
        do return end;
    end

    -- Attention: setAngleRate and setTargetAngle take a Degree. A plain number found no overload, the Lua error stopped openGeocache right
    -- after the opened flag: the lid did not move and showGeocacheItem never ran (the crate was invisible, but could be taken).
    if (true == instant) then
        hinge:setAngleRate(Degree(GEOCACHE_LID_INSTANT_RATE));
    else
        hinge:setAngleRate(Degree(geocache.lidOpenRate or 60));
    end
    hinge:setTargetAngle(Degree(geocache.lidOpenAngle or 90));
end

-- Holds the lid of a not yet opened chest shut. The JointHingeActuatorComponent turns to its MaxAngleLimit on every connect, whatever
-- 'TargetAngle' says, so without this the lid was already open (or hanging somewhere) while the chest was still hidden.
function closeGeocacheLid(geocache)
    if (nil == geocache or nil == geocache.lid) then
        do return end;
    end

    local lid = AppStateManager:getGameObjectController():getGameObjectFromName(geocache.lid);
    if (nil == lid) then
        do return end;
    end

    local hinge = lid:getJointHingeActuatorComponent();
    if (nil == hinge) then
        do return end;
    end

    hinge:setAngleRate(Degree(GEOCACHE_LID_INSTANT_RATE));
    hinge:setTargetAngle(Degree(0));
end

-- Shows the treasure in the chest, if it has not been taken yet.
function showGeocacheItem(geocache)
    if (nil == geocache.item) then
        do return end;
    end

    local item = AppStateManager:getGameObjectController():getGameObjectFromName(geocache.item);
    if (nil ~= item and false == isItemTaken(item)) then
        item:setVisible(true);
    end
end

-- The right code was entered (reactOnClosed of the VirtualNumpadComponent, see PrehistoricLax.lua): the chest opens for good.
function openGeocache(sceneName)
    local geocache = GEOCACHES[sceneName];
    if (nil == geocache or true == isGeocacheOpened(sceneName)) then
        do return end;
    end

    if (nil ~= geocache.openedFlag) then
        setWorldFlag(geocache.openedFlag);
    end
    openGeocacheLid(geocache, false);
    showGeocacheItem(geocache);

    local soundObject = AppStateManager:getGameObjectController():getGameObjectFromName(geocache.soundObject);
    if (nil ~= soundObject) then
        local sound = soundObject:getSimpleSoundComponent();
        if (nil ~= sound) then
            sound:setActivated(false);
            sound:setActivated(true);
        end
    end
end

-- The magic of the player (global.scene): sound "Magic" (Magic4.wav) and, with withGlitter, the golden sparkles "MagicGlitter" (TreasureGlitter,
-- like at the chest of Level10) around him. Used when a geocache is found and when the elder of Level4 grants his level.
function playPlayerMagic(withGlitter)
    local player = AppStateManager:getGameObjectController():getGameObjectFromName("PrehistoricLax");
    if (nil == player) then
        do return end;
    end

    local sound = player:getSimpleSoundComponentFromName("Magic");
    if (nil ~= sound) then
        -- Off and on again, so it plays from the start.
        sound:setActivated(false);
        sound:setActivated(true);
    end

    if (true == withGlitter) then
        local glitter = player:getParticleFxComponentFromName("MagicGlitter");
        if (nil ~= glitter) then
            glitter:setActivated(false);
            glitter:setActivated(true);
        end
    end
end

-- Shows the objects of the cache in the current scene. withSound: only when it has just been found.
function revealGeocache(sceneName, withSound)
    local geocache = GEOCACHES[sceneName];
    if (nil == geocache) then
        do return end;
    end

    -- Magic4.wav on the player (global.scene, "Magic"): it is heard wherever the player is, also when the marker was set on the map
    -- far away from the chest (the sound of the chest itself fades with the distance). First, so nothing below can swallow it.
    if (true == withSound) then
        playPlayerMagic(false);
    end

    local controller = AppStateManager:getGameObjectController();
    for i = 1, #geocache.objects do
        local object = controller:getGameObjectFromName(geocache.objects[i]);
        if (nil ~= object) then
            object:setVisible(true);
            local physicsComponent = object:getPhysicsComponent();
            if (nil ~= physicsComponent) then
                physicsComponent:setCollidable(true);
            end
            log("[Geocache] Shown: " .. geocache.objects[i]);
        else
            log("[Geocache] Object not found in " .. sceneName .. ": " .. geocache.objects[i]);
        end
    end

    local soundObject = controller:getGameObjectFromName(geocache.soundObject);
    if (nil == soundObject) then
        do return end;
    end

    if (nil ~= geocache.glitterName) then
        local glitter = soundObject:getParticleFxComponentFromName(geocache.glitterName);
        if (nil ~= glitter) then
            glitter:setActivated(true);
        end
    end
end

-- Called by the exploration map whenever the player has set or changed an own marker (reactOnUserMarkerSet, registered in
-- MainGameObject.lua). cellX, cellY: local cell of the scene, counted from the bottom left, starting at 0.
-- Returns true, if a geocache has just been found.
function checkGeocacheMarker(explorationMap, sceneName, cellX, cellY, label)
    -- An empty label is no marker
    if (nil == label or "" == label) then
        return false;
    end

    local geocache = GEOCACHES[sceneName];
    if (nil == geocache or true == isWorldFlagSet(geocache.flag)) then
        return false;
    end

    local cell = explorationMap:getSceneCellOfPosition(sceneName, Vector3(geocache.x, geocache.y, geocache.z));
    if (cell.x ~= cellX or cell.y ~= cellY) then
        log("[Geocache] Marker in " .. sceneName .. " cell " .. tostring(cellX) .. ", " .. tostring(cellY) .. ", the cache is in cell "
            .. tostring(cell.x) .. ", " .. tostring(cell.y) .. ".");
        return false;
    end

    log("[Geocache] Found: " .. sceneName .. " (marker in cell " .. tostring(cellX) .. ", " .. tostring(cellY) .. ").");
    setWorldFlag(geocache.flag);

    -- The marker can be set from any scene. Then the cache is simply there, the next time the player comes (revealFoundGeocaches).
    -- Shown first and the green border of the map afterwards: an error there must not keep the chest hidden.
    local currentSceneName = Core:getSceneName();
    if (currentSceneName == sceneName) then
        revealGeocache(sceneName, true);
        -- Attention: in Level10 the sound came, but the chest only appeared after leaving the level and coming back. The reveal on
        -- entering runs in the update of MainGameObject.lua (revealFoundGeocaches) and that one works, so the same is done once more in
        -- the next update, outside of the map's marker callback. It also holds the lid shut like on entering (closeGeocacheLid).
        GeocacheRevealRequested = true;
    else
        log("[Geocache] Current scene is " .. tostring(currentSceneName) .. ", the cache appears when " .. sceneName .. " is entered.");
        playPlayerMagic(false);
    end

    local ok, errorMessage = pcall(updateLevelMysteries);
    if (false == ok) then
        log("[Geocache] Error in updateLevelMysteries: " .. tostring(errorMessage));
    end
    return true;
end

-- The cache counts as found only in the moment a marker is set (reactOnUserMarkerSet). A marker that is already in the right cell, but whose
-- moment was missed, left the chest hidden for good: the map shows the marker, so setting it again changed nothing for the player.
-- That happens e.g. when the marker was set before a save game was loaded, or in an editor test (the world flags start empty, the markers
-- of the map stay). Here such a marker simply counts as well.
function adoptExistingGeocacheMarker(sceneName)
    local geocache = GEOCACHES[sceneName];
    if (nil == geocache or true == isWorldFlagSet(geocache.flag)) then
        do return end;
    end

    local mainGameObject = AppStateManager:getGameObjectController():getGameObjectFromName("MainGameObject");
    if (nil == mainGameObject) then
        do return end;
    end
    local explorationMap = mainGameObject:getExplorationMapComponent();
    if (nil == explorationMap) then
        do return end;
    end

    local cell = explorationMap:getSceneCellOfPosition(sceneName, Vector3(geocache.x, geocache.y, geocache.z));
    if (cell.x < 0 or false == explorationMap:hasUserMarker(sceneName, cell.x, cell.y)) then
        do return end;
    end

    log("[Geocache] Already a marker in the cell of the cache: " .. sceneName .. " counts as found.");
    setWorldFlag(geocache.flag);
    updateLevelMysteries();
end

-- Shows the already found cache of the current scene. Called once in the first update of MainGameObject.lua: in connect it would
-- be too early, the objects hide themselves at the end of their own connect (HideOnConnect).
function revealFoundGeocaches()
    local sceneName = Core:getSceneName();
    adoptExistingGeocacheMarker(sceneName);
    if (true == isGeocacheFound(sceneName)) then
        revealGeocache(sceneName, false);
    end

    -- Opened before: it stays open, and the treasure is there until it is taken. Otherwise the lid is held shut.
    local geocache = GEOCACHES[sceneName];
    if (true == isGeocacheOpened(sceneName)) then
        openGeocacheLid(geocache, true);
        showGeocacheItem(geocache);
    else
        closeGeocacheLid(geocache);
    end
end

function isItemLocked(itemGameObject)
    local bossName = ITEM_UNLOCKS[itemGameObject:getName()];
    return nil ~= bossName and false == isBossDefeated(bossName);
end

-- Everything the player has unlocked in the course of the game, read from the world flags. Called in
-- connect, and again right after an item that grants an ability has been taken.
function applyAbilities(prehistoricLax)
    playerController = prehistoricLax:getPlayerControllerJumpNRunComponent();
    playerController:setCanSlide(isWorldFlagSet(ABILITY_CAN_SLIDE));
    applySpeedShoes(prehistoricLax);
end

-- The speeds come from PLAYER_WALK_SPEED / PLAYER_RUN_SPEED, never from the physics component: it is changed here at runtime,
-- so reading it back could boost twice resp. take over a runtime value.
function applySpeedShoes(prehistoricLax)
    local physics = prehistoricLax:getPhysicsActiveComponent();
    playerController = prehistoricLax:getPlayerControllerJumpNRunComponent();
    -- Attention: formerly always true. The acceleration belongs to the speed shoes, without them (new run, or died
    -- before saving) it is off again.
    local hasSpeedShoes = isWorldFlagSet(ABILITY_SPEED_SHOES);
    playerController:setUseAcceleration(hasSpeedShoes);
    -- The jump on land, see PLAYER_JUMP_FORCE.
    playerController:setJumpForce(PLAYER_JUMP_FORCE);

    local baseSpeed = PLAYER_WALK_SPEED;
    local baseMaxSpeed = PLAYER_RUN_SPEED;

    if (true == hasSpeedShoes) then
        -- Attention: formerly Speed and MaxSpeed were both multiplied. But without the shoes the player runs at MaxSpeed
        -- at once (RunAfterWalkTime 0), with the acceleration he started at Speed (6 * 1.3 = 7.8 instead of 10) and needed
        -- AccelerationDuration (10 s in the scene) to get to the top - so with the shoes he was slower than without.
        -- Now the ramp starts at the normal running speed and goes up from there.
        -- The ramp starts at the walking speed of the scene (Speed, e.g. 4) and goes up to the boosted max speed.
        physics:setSpeed(baseSpeed);
        physics:setMaxSpeed(baseMaxSpeed * SPEED_SHOES_FACTOR);
        playerController:setAccelerationDuration(SPEED_SHOES_RAMP_TIME);
    else
        -- Without the shoes the player only walks (RunAfterWalkTime 0 = never run), with the Speed of the scene (4).
        physics:setSpeed(baseSpeed);
        physics:setMaxSpeed(baseSpeed);
    end
end

-- Called in connect of MainGameObject.lua: removes what was taken, and the doors that were opened with a key (isLockOpened)
function applyWorldState()
    -- "Item" too: the meat and the life items are walked into resp. taken there, and stay gone for good.
    local itemCategories = { "PointOfInterest", "Item" };
    for i = 1, #itemCategories do
        local objects = AppStateManager:getGameObjectController():getGameObjectsFromCategory(itemCategories[i]);

    -- Attention: the table from C++ is filled starting at index 0, so '#' and a numeric loop are both
    -- wrong here. pairs() does not care about the base.
    for key, object in pairs(objects) do
        local item = AppStateManager:getGameObjectController():castGameObject(object);

        if (true == isItemTaken(item) or true == isLockOpened(item)) then
            AppStateManager:getGameObjectController():deleteGameObject(item:getId());
        -- Attention: Is not used, point of interest items like speed shoes are visible always, but there is a gate, which does not open, until a boss is defeated
        --elseif (true == isItemLocked(item)) then
        --    item:setVisible(false);
        end
    end
    end

    -- A defeated boss does not come back. Only in the real game, see isBossDefeated: in the editor the boss is
    -- there every time.
    local enemies = AppStateManager:getGameObjectController():getGameObjectsFromCategory("Enemy");
    for key, object in pairs(enemies) do
        local enemy = AppStateManager:getGameObjectController():castGameObject(object);

        if (true == isBossTagName(enemy:getTagName()) and true == isBossDefeated(enemy:getTagName())) then
            AppStateManager:getGameObjectController():deleteGameObject(enemy:getId());
        end
    end

    -- A smashed crumble wall stays open (the secret passages), see setWallCrumbled.
    local walls = AppStateManager:getGameObjectController():getGameObjectsFromComponent("PhysicsCrumbleComponent");
    if (nil ~= walls) then
        for key, object in pairs(walls) do
            local wall = AppStateManager:getGameObjectController():castGameObject(object);
            if (true == isWallCrumbled(wall)) then
                AppStateManager:getGameObjectController():deleteGameObject(wall:getId());
            end
        end
    end
end

-- Called by a boss when it dies: the items that waited for it appear.
-- Attention: Is not used, point of interest items like speed shoes are visible always, but there is a gate, which does not open, until a boss is defeated
function revealUnlockedItems()
    local objects = AppStateManager:getGameObjectController():getGameObjectsFromCategory("PointOfInterest");

    for key, object in pairs(objects) do
        local item = AppStateManager:getGameObjectController():castGameObject(object);

        if (nil ~= ITEM_UNLOCKS[item:getName()] and false == isItemLocked(item)) then
            item:setVisible(true);
        end
    end
end

-- Re-applies every lever that has already been pulled in this run. After a scene change the gate is
-- back at its authored position, but the lever counts as pulled - so it is opened again here, without
-- animation and without locking the player.
function applyPulledLevers()
    -- A new scene: none of its levers has swung yet, see swingLever.
    swungLeverIds = {};

    local mechanics = AppStateManager:getGameObjectController():getGameObjectsFromCategory("Mechanics");

    for key, mechanicGameObject in pairs(mechanics) do
        -- The table holds the raw pointer. Without the cast lua only sees part of the class, which is
        -- why getTagName() worked and getName() came back nil.
        local leverGameObject = AppStateManager:getGameObjectController():castGameObject(mechanicGameObject);

        if (leverGameObject:getTagName() == "Lever" and true == isLeverPulled(leverGameObject)) then
            swingLever(leverGameObject, getLeverSwingSign(leverGameObject));
            AppStateManager:getGameObjectController():activateGameObjectComponentsFromReferenceId(leverGameObject:getReferenceId(), true);
        end
    end
end

function findSavepointIndex(savepointName)
    for i = 1, #SAVEPOINTS do
        if (SAVEPOINTS[i].name == savepointName) then
            return i;
        end
    end
    return nil;
end

-- The full path of a file of the save game system, in the folder of the save games. Needs
-- Core:getSaveFilePathName bound to Lua.
function getSavePath(name, fileEnding)
    return Core:getSaveFilePathName(name, fileEnding);
end

---------------------------------------------------------------------------------------------------
-- Players and the list of their save games
--
-- The menu lets the player type in a name. Everything that belongs to that name - the save games, the
-- screenshots, later the highscore - carries it in its file name, so deleting a player deletes all of it.
---------------------------------------------------------------------------------------------------

DEFAULT_PLAYER_NAME = "Player";
PLAYER_NAME_MAX_LENGTH = 16;

-- The list of all players, one name per line, in the folder of the save games.
PLAYERS_FILE_NAME = "players";

-- The name of the player lives in the global values: they survive every scene change of the game and are part
-- of the save game, so a loaded game knows whose it is. Only for the game, the menu has its own module.
function getPlayerName()
    local value = AppStateManager:getGameProgressModule():getGlobalValue("PlayerName");
    if (nil == value) then
        return DEFAULT_PLAYER_NAME;
    end
    return value:getValueString();
end

function setPlayerName(playerName)
    AppStateManager:getGameProgressModule():setGlobalStringValue("PlayerName", playerName);
end

-- The name becomes part of file names, and the underscore separates it from the date in the name of a save
-- game. So only letters, digits and '-' stay, spaces are removed. Returns an empty string if nothing is left.
function cleanPlayerName(text)
    local name = tostring(text or "");
    name = string.gsub(name, "%s+", "");
    name = string.gsub(name, "[^%w%-]", "");
    return string.sub(name, 1, PLAYER_NAME_MAX_LENGTH);
end

local function readLines(path)
    local lines = {};

    local file = io.open(path, "r");
    if (nil == file) then
        return lines;
    end

    for line in file:lines() do
        line = string.gsub(line, "\r", "");
        if (line ~= "") then
            lines[#lines + 1] = line;
        end
    end
    file:close();

    return lines;
end

local function writeLines(path, lines)
    local file = io.open(path, "w");
    if (nil == file) then
        log("[init] Could not write '" .. path .. "'.");
        return;
    end

    for i = 1, #lines do
        file:write(lines[i] .. "\n");
    end
    file:close();
end

function makeSaveName()
    return getPlayerName() .. "_" .. os.date("%Y-%m-%d_%H-%M-%S");
end

-- 3725 seconds -> "1:02:05"
function formatPlayTime(seconds)
    local total = math.floor(seconds or 0);
    local hours = math.floor(total / 3600);
    local minutes = math.floor((total % 3600) / 60);
    return string.format("%d:%02d:%02d", hours, minutes, total % 60);
end

-- The play time of a save game in seconds, or nil for an older save game without one.
function readPlayTime(saveName)
    local lines = readLines(getSavePath(saveName, PLAY_TIME_ENDING));
    if (nil == lines[1]) then
        return nil;
    end
    return tonumber(lines[1]);
end

local function getGlobalNumber(name)
    local globalValue = AppStateManager:getGameProgressModule():getGlobalValue(name);
    if (nil == globalValue) then
        return nil;
    end
    return math.floor(globalValue:getValueNumber());
end

-- The lines of the side file of a save game: play time, level, experience, scene. Called in saveGame after
-- pushPlayerAttributesToProgress, so the global values are the ones that are saved.
function makeSaveInfoLines(playTime)
    return
    {
        tostring(playTime),
        tostring(getGlobalNumber("Level") or 1),
        tostring(getGlobalNumber("Experience") or 0),
        AppStateManager:getGameProgressModule():getCurrentSceneName(),
        -- The walked meters of the run (line 5, older save games do not have it).
        tostring(getGlobalNumber("WalkedDistance") or 0)
    };
end

-- What the load menu shows of a save game, without reading the save game itself (that would replace the global values of
-- the running game). An older save game only has the play time or nothing, the missing fields are nil.
function readSaveInfo(saveName)
    local lines = readLines(getSavePath(saveName, PLAY_TIME_ENDING));
    return
    {
        playTime = tonumber(lines[1] or ""),
        level = tonumber(lines[2] or ""),
        experience = tonumber(lines[3] or ""),
        scene = lines[4],
        walkedDistance = tonumber(lines[5] or "")
    };
end

local function getSaveIndexPath(playerName)
    return getSavePath(playerName .. "_saves", SAVE_INDEX_ENDING);
end

-- The names of the save games of a player, the oldest first. Without a name: the current player.
function readSaveIndex(playerName)
    return readLines(getSaveIndexPath(playerName or getPlayerName()));
end

function writeSaveIndex(names, playerName)
    writeLines(getSaveIndexPath(playerName or getPlayerName()), names);
end

-- The newest save game that really exists. Someone may have deleted one by hand.
function getLatestSaveName(playerName)
    local names = readSaveIndex(playerName);

    for i = #names, 1, -1 do
        if (true == AppStateManager:getGameProgressModule():hasSaveGame(names[i])) then
            return names[i];
        end
    end
    return nil;
end

function hasSaveGame(playerName)
    return nil ~= getLatestSaveName(playerName);
end

function readPlayers()
    return readLines(getSavePath(PLAYERS_FILE_NAME, SAVE_INDEX_ENDING));
end

function writePlayers(names)
    writeLines(getSavePath(PLAYERS_FILE_NAME, SAVE_INDEX_ENDING), names);
end

-- The stored spelling of a player, or nil. Case does not matter: the file system does not care either, so
-- "max" and "Max" would be the same files.
function findPlayer(playerName)
    local wanted = string.lower(playerName);
    local players = readPlayers();

    for i = 1, #players do
        if (string.lower(players[i]) == wanted) then
            return players[i];
        end
    end
    return nil;
end

-- Adds a new player. Returns the name as it is stored, which is the old spelling if he exists already.
function addPlayer(playerName)
    local existing = findPlayer(playerName);
    if (nil ~= existing) then
        return existing;
    end

    local players = readPlayers();
    players[#players + 1] = playerName;
    writePlayers(players);

    return playerName;
end

-- Deletes the player with ALL of his save games and screenshots. A highscore entry is to be removed here too,
-- as soon as there is one.
function deletePlayer(playerName)
    local saves = readSaveIndex(playerName);
    for i = 1, #saves do
        os.remove(getSavePath(saves[i], SAVE_FILE_ENDING));
        os.remove(getSavePath(saves[i], SCREENSHOT_ENDING));
        os.remove(getSavePath(saves[i], PLAY_TIME_ENDING));
    end
    os.remove(getSaveIndexPath(playerName));
    -- 'Finished the game once' belongs to the player too, see markGameCompleted.
    os.remove(getCompletedFilePath(playerName));
    -- And so do his achievements and the counters behind them, see ACHIEVEMENTS.
    forgetAchievements(playerName);

    local wanted = string.lower(playerName);
    local remaining = {};
    local players = readPlayers();
    for i = 1, #players do
        if (string.lower(players[i]) ~= wanted) then
            remaining[#remaining + 1] = players[i];
        end
    end
    writePlayers(remaining);
end

-- What the menu hands over to the game, in the current save game name of the Core:
--   "Max"                         continue: the newest save game of Max, or a new run if he has none
--   "Max_NEW"                     new game of Max, whatever he has saved
--   "Max_NEWHARD"                 new game of Max on HARD, see DifficultyLevels
--   "Max_2026-10-09_16-33-31"     exactly this save game of Max
-- Returns the player name, the save game name (or nil), whether it is a new run and, for a new run, its difficulty.
-- A player name can never contain '_' (cleanPlayerName), so the suffixes are unambiguous.
NEW_RUN_SUFFIX = "_NEW";
NEW_HARD_RUN_SUFFIX = "_NEWHARD";

function splitStartName(startName)
    if (string.sub(startName, -#NEW_HARD_RUN_SUFFIX) == NEW_HARD_RUN_SUFFIX) then
        return string.sub(startName, 1, #startName - #NEW_HARD_RUN_SUFFIX), nil, true, DIFFICULTY_HARD;
    end

    if (string.sub(startName, -#NEW_RUN_SUFFIX) == NEW_RUN_SUFFIX) then
        return string.sub(startName, 1, #startName - #NEW_RUN_SUFFIX), nil, true, DIFFICULTY_NORMAL;
    end

    local playerName = string.match(startName, "^(.+)_%d%d%d%d%-%d%d%-%d%d_%d%d%-%d%d%-%d%d$");
    if (nil ~= playerName) then
        return playerName, startName, false;
    end

    return startName, nil, false;
end

-- The exploration map (visited scenes, explored cells, revealed scenes, marker states) lives in the MiniMapModule
-- of the engine. It survives every scene change, but it is not part of the global values. So at a save point it is
-- put into the global values as one string, and after loading it is taken over from there again.
EXPLORATION_STATE_NAME = "ExplorationState";

-- Called by saveGame, right before the file is written.
function storeExplorationState()
    local mainGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(MAIN_GAMEOBJECT_ID);
    if (nil == mainGameObject) then
        do return end;
    end

    local explorationMap = mainGameObject:getExplorationMapComponent();
    if (nil == explorationMap) then
        do return end;
    end

    AppStateManager:getGameProgressModule():setGlobalStringValue(EXPLORATION_STATE_NAME, explorationMap:getExplorationState());
end

-- Called in connect of MainGameObject.lua. After loading (or a new run) the map gets the state of the global values:
-- the one of the save game, or none for a new run. A scene without a map (the intro) leaves it for the next scene.
-- Attention: the state is replaced as a whole. Cells explored after saving are gone again, exactly like the taken items.
function applyExplorationState(explorationMap)
    if (false == Session.restoreExploration or nil == explorationMap) then
        do return end;
    end
    Session.restoreExploration = false;

    local explorationState = "";
    local value = AppStateManager:getGameProgressModule():getGlobalValue(EXPLORATION_STATE_NAME);
    if (nil ~= value) then
        explorationState = value:getValueString();
    end

    explorationMap:setExplorationState(explorationState);
end

-- Called by the save point.
function saveGame(savepointName)
    pushPlayerAttributesToProgress();
    storeExplorationState();

    local savepointIndex = findSavepointIndex(savepointName);
    if (nil == savepointIndex) then
        log("[init] Save point '" .. toString(savepointName) .. "' is not in SAVEPOINTS - the save game will not know where to come back.");
    else
        AppStateManager:getGameProgressModule():setGlobalNumberValue("SavepointIndex", savepointIndex);
    end

    local playTime = math.floor(Session.playTime or 0);
    AppStateManager:getGameProgressModule():setGlobalNumberValue(PLAY_TIME_KEY, playTime);
    log("[init] Save game: play time " .. formatPlayTime(playTime) .. ", walked distance " .. formatWalkedDistance(getPlayerAttributeNumber("WalkedDistance")) ..
        ", coins " .. tostring(math.floor(getPlayerAttributeNumber("Coins") or 0)) .. ", killed enemies " .. tostring(math.floor(getPlayerAttributeNumber("KilledEnemies") or 0)));

    local saveName = makeSaveName();
    AppStateManager:getGameProgressModule():saveProgress(saveName, true, SAVE_SCENE_SNAPSHOT);
    -- What the run counted since the last save point (coins, ...) is safe now, see ACHIEVEMENTS.
    commitAchievementStats();
    -- From now on a death comes back here, see getRunSaveName.
    Session.runSaveName = saveName;
    Session.isNewRun = false;

    -- Screenshot and ring in a pcall: if the paths are not available in Lua yet, the save game itself
    -- must still be there.
    local success, errorMessage = pcall(function()
        -- Small on purpose: a full size png took long enough to make the game hang at the save point.
        Core:createThumbnailScreenshot(getSavePath(saveName, SCREENSHOT_ENDING), SCREENSHOT_WIDTH);
        -- For the load menu, see readSaveInfo: play time, level, experience and the scene of the save point.
        writeLines(getSavePath(saveName, PLAY_TIME_ENDING), makeSaveInfoLines(playTime));

        local names = readSaveIndex();
        names[#names + 1] = saveName;

        while (#names > SAVE_SLOT_COUNT) do
            local oldest = table.remove(names, 1);
            os.remove(getSavePath(oldest, SAVE_FILE_ENDING));
            os.remove(getSavePath(oldest, SCREENSHOT_ENDING));
            os.remove(getSavePath(oldest, PLAY_TIME_ENDING));
end

        writeSaveIndex(names);
    end);

    if (false == success) then
        log("[init] Screenshot or save ring failed: " .. toString(errorMessage));
    end
end

-- Back to the last save point: the values come from the file, the scene from the SAVEPOINTS table.
function loadGame(requestedSaveName)
    local gameProgressModule = AppStateManager:getGameProgressModule();
    local saveName = requestedSaveName or getLatestSaveName(getPlayerName());

    if (nil == saveName) then
        startNewRun();
        do return end;
    end

    -- The loaded save game is the one this run continues from, see getRunSaveName.
    Session.runSaveName = saveName;
    Session.isNewRun = false;
    -- The coins since the last save point lie in the level again, so they must not count twice, see ACHIEVEMENTS.
    discardAchievementRunStats();
    -- The attributes come from the save game: readSaveGame puts them in place. With the scene snapshot the next level takes them from
    -- the global values, see pullPlayerAttributesFromProgress.
    Session.playerAttributes = nil;

    -- The values of the file replace the globals. The scene that is left must not push its own values over
    -- them in disconnect.
    Session.isRespawning = true;
    -- The map of the next scene takes over the explored cells of the save game, see applyExplorationState.
    Session.restoreExploration = true;

    if (true == SAVE_SCENE_SNAPSHOT) then
        -- The snapshot brings the scene and the player position with it.
        gameProgressModule:loadProgress(saveName, true, false);
        setWorldFlag(GAME_LOADED_FLAG);
        do return end;
    end

    local savepoint = readSaveGame(saveName);
    if (nil == savepoint) then
        startNewRun();
        do return end;
    end

    gameProgressModule:setRequestedTargetLocationName(savepoint.name);
    gameProgressModule:changeScene(savepoint.scene);
end

-- Reads the save game into the global values and gives back its save point, or nil if the file cannot be read or has
-- no valid save point. Used by loadGame and prepareGameStart.
function readSaveGame(saveName)
    local gameProgressModule = AppStateManager:getGameProgressModule();

    -- Attention: NOT loadProgress. That one loads asynchronously (a delay process, half a second later), so the
    -- SavepointIndex below was not there yet: the save game counted as one without a save point and Level1 was
    -- started. loadGlobalValues reads the file right now.
    -- Cleared before, like in startNewRun: values of the failed run that are not in the file (a lever pulled after
    -- saving) must not survive. The player stays the same.
    local playerName = getPlayerName();
    gameProgressModule:clearGlobalValues();
    setPlayerName(playerName);
    -- Nothing of the attributes of the running game survives. A save game that can not be read: the next level starts with the start values.
    Session.playerAttributes = nil;

    if (false == gameProgressModule:loadGlobalValues(saveName)) then
        log("[init] The save game '" .. toString(saveName) .. "' could not be read - starting over.");
        return nil;
    end

    -- The file brings the player name it was saved with, the one who is playing wins.
    setPlayerName(playerName);
    setWorldFlag(GAME_LOADED_FLAG);

    -- The attributes of the save game are those of the running game now, see PLAYER_ATTRIBUTES_RUN_KEY.
    takePlayerAttributesFromSaveGame();

    -- A save game chosen in the menu counts on from its own play time. After a death the time of the run just goes on.
    if (true == Session.restorePlayTime) then
        Session.restorePlayTime = false;
        local playTime = gameProgressModule:getGlobalValue(PLAY_TIME_KEY);
        Session.playTime = 0;
        if (nil ~= playTime) then
            Session.playTime = playTime:getValueNumber();
        end
    end

    local savepointIndex = gameProgressModule:getGlobalValue("SavepointIndex");
    local savepoint = nil;
    if (nil ~= savepointIndex) then
        savepoint = SAVEPOINTS[savepointIndex:getValueNumber()];
    end

    if (nil == savepoint) then
        log("[init] The save game has no valid save point - starting over.");
    end
    return savepoint;
end

-- Global values the load menu hands over to GameState::enter (C++): the scene of the save point and the save point
-- the player starts at. GameState::enter empties them again after reading.
START_SCENE_KEY = "StartScene";
START_LOCATION_KEY = "StartLocation";

-- Called by the load menu right before the GameState is pushed. Reads the chosen save game already there, so the
-- GameState starts directly in the scene of its save point. Before, the GameState always loaded Level1 first and
-- loadGameOnStart changed to the save point scene from there: two scene loads, and the Level1 music faded into the
-- music of the save point. Sets GAME_LOADED_FLAG (readSaveGame), so loadGameOnStart does nothing anymore.
-- If the save game cannot be read, nothing is handed over: the GameState starts with Level1 and loadGameOnStart
-- decides there, as before.
function prepareGameStart()
    if (false == isWorldStateActive() or true == SAVE_SCENE_SNAPSHOT) then
        do return end;
    end

    local startName = Core:getCurrentSaveGameName();
    if (nil == startName or "" == startName) then
        do return end;
    end

    local playerName, saveName, isNewRun = splitStartName(startName);
    if (true == isNewRun) then
        do return end;
    end

    if (nil == saveName) then
        saveName = getLatestSaveName(playerName);
    end

    if (nil == saveName) then
        do return end;
    end

    setPlayerName(playerName);

    -- The same as in loadGame: the save game is the one this run continues from, the scene that is left (the running
    -- game below the menu) must not push its values over the loaded ones in disconnect, and the map takes over the
    -- explored cells of the save game.
    Session.runSaveName = saveName;
    Session.isNewRun = false;
    Session.isRespawning = true;
    Session.restoreExploration = true;
    -- The play time of the save game, see readSaveGame.
    Session.restorePlayTime = true;

    local savepoint = readSaveGame(saveName);
    local gameProgressModule = AppStateManager:getGameProgressModule();

    if (nil == savepoint) then
        -- Nothing half loaded stays behind, loadGameOnStart in Level1 takes over.
        gameProgressModule:clearGlobalValues();
        setPlayerName(playerName);
        Session.runSaveName = nil;
        do return end;
    end

    gameProgressModule:setGlobalStringValue(START_SCENE_KEY, savepoint.scene);
    gameProgressModule:setGlobalStringValue(START_LOCATION_KEY, savepoint.name);
end

-- Called in connect of MainGameObject.lua. The menu has put into the Core what is to be started, see
-- splitStartName. Loads the save game, once per run. Returns true if the load was started: the scene is about
-- to be replaced and nothing else may happen in that connect.
function loadGameOnStart()
    if (false == isWorldStateActive()) then
        return false;
    end

    if (true == isWorldFlagSet(GAME_LOADED_FLAG)) then
        return false;
    end

    -- Set right away: with or without a save game, the connect of every following scene must not try again.
    setWorldFlag(GAME_LOADED_FLAG);

    local startName = Core:getCurrentSaveGameName();
    if (nil == startName or "" == startName) then
        -- Started without the menu, e.g. straight from the editor into the game. A death then takes the newest save game,
        -- as before, see getRunSaveName.
        Session.runSaveName = nil;
        Session.isNewRun = false;
        return false;
    end

    local playerName, saveName, isNewRun, difficulty = splitStartName(startName);
    setPlayerName(playerName);

    if (true == isNewRun) then
        -- The difficulty of a new run comes from the menu. A loaded game brings its own in the save game.
        setDifficulty(difficulty);
        -- Start in the menu: the save games of the player belong to an older run, a death must not load them.
        Session.runSaveName = nil;
        Session.isNewRun = true;
        Session.playTime = 0;
        Session.restorePlayTime = false;
        applyPlayerStartValues();
        return false;
    end

    if (nil == saveName) then
        saveName = getLatestSaveName(playerName);
    end

    if (nil == saveName) then
        -- A new player.
        Session.runSaveName = nil;
        Session.isNewRun = true;
        Session.playTime = 0;
        Session.restorePlayTime = false;
        applyPlayerStartValues();
        return false;
    end

    -- Continue in the menu: the run goes on from the play time of the save game, see readSaveGame.
    Session.restorePlayTime = true;
    loadGame(saveName);
    return true;
end

-- The save game a death goes back to, or nil: then the run starts over (startNewRun). Only a save game of the run that is
-- being played counts. Started without the menu (editor), the newest save game of the player is taken, as before.
function getRunSaveName()
    if (nil ~= Session.runSaveName) then
        return Session.runSaveName;
    end
    if (true == Session.isNewRun) then
        return nil;
    end
    return getLatestSaveName(getPlayerName());
end

-- Death without a save point, or a new game. Nothing of the failed run may survive: attributes,
-- collected items, defeated bosses, unlocked abilities.
function startNewRun()
    Session.isRespawning = true;
    -- What the failed run counted after its last save point is gone with it, see ACHIEVEMENTS.
    discardAchievementRunStats();
    -- The run starts over without a save game, see getRunSaveName.
    Session.runSaveName = nil;
    Session.isNewRun = true;
    -- The global values are empty, so the map of the next scene forgets everything, see applyExplorationState.
    Session.restoreExploration = true;
    -- A new run starts at 0, the time of the failed one is gone with it.
    Session.playTime = 0;
    -- The monk lock (MONK.lockTime) starts over too, see updateMonk in PrehistoricLax.lua.
    Session.monkClock = 0;
    Session.monkWindowStart = nil;
    Session.monkWindowHealed = 0;
    Session.restorePlayTime = false;
    -- No teleporter arrival in the start scene.
    Session.teleportArrival = nil;

    -- The player stays the same, only his progress is gone. So does the difficulty: a death on HARD stays on HARD.
    local playerName = getPlayerName();
    local difficulty = getDifficulty();
    AppStateManager:getGameProgressModule():clearGlobalValues();
    setPlayerName(playerName);
    setDifficulty(difficulty);
    -- The attributes start over too.
    applyPlayerStartValues();

    -- A new run must not load the old save game again in connect.
    setWorldFlag(GAME_LOADED_FLAG);

    AppStateManager:getGameProgressModule():changeScene(START_SCENE_NAME);
end

-- Plays the enemy's SimpleSoundComponent named "Telegraph" at the start of its wind-up (telegraphTime), if it has one. An enemy without
-- it simply stays silent, the slowed clip is the warning then. Off and on again, so it restarts.
function playEnemyTelegraphSound(enemyGameObject)
    if (nil == enemyGameObject) then
        do return end;
    end

    local telegraphSound = enemyGameObject:getSimpleSoundComponentFromName("Telegraph");
    if (nil ~= telegraphSound) then
        telegraphSound:setActivated(false);
        telegraphSound:setActivated(true);
    end
end

-- Plays the enemy's SimpleSoundComponent named "Attack" when its blow hits the player (the rhino's kick), if it has one.
-- Off and on again, so the sound restarts even if the last one is still playing.
function playEnemyAttackSound(enemyGameObject)
    if (nil == enemyGameObject) then
        do return end;
    end

    local attackSound = enemyGameObject:getSimpleSoundComponentFromName("Attack");
    if (nil ~= attackSound) then
        attackSound:setActivated(false);
        attackSound:setActivated(true);
    end
end

-- Plays the enemy's SimpleSoundComponent named "Hurt", if it has one. An enemy without it simply stays silent.
-- Off and on again, so the sound restarts even if the last one is still playing (two hits in quick succession).
function playEnemyHurtSound(enemyGameObject)
    if (nil == enemyGameObject) then
        do return end;
    end

    local hurtSound = enemyGameObject:getSimpleSoundComponentFromName("Hurt");
    if (nil ~= hurtSound) then
        hurtSound:setActivated(false);
        hurtSound:setActivated(true);
    end
end

-- Damage reaction of an enemy: ANIM_TAKE_DAMAGE plus the "Hurt" sound, if the enemy has one. Called from the
-- enemy's onEnemyHit, returns the time the animation runs. Every enemy goes through here, so all of them react
-- the same way.
--
-- Attention: the clip is blended LOOPING, exactly like the attack and for the same reason. A non looping clip
-- blocks every other blend until it has played to the end, and the enemy's MovingBehavior slows the clip down
-- while the enemy stands still - the enemy would get stuck in its damage pose. The returned timer ends it.
function startEnemyDamageAnimation(animationBlender, profile, enemyGameObject)
    playEnemyHurtSound(enemyGameObject);
    animationBlender:blend5(AnimationBlender.ANIM_TAKE_DAMAGE, AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, true);
    return profile.damageDuration;
end

-- Back to the enemy's locomotion (profile.locomotionAnimation, e.g. walking for the rhino, idle for the beaver)
-- once the damage animation has run its time. Called from the enemy's update. Without a profile: idle.
function endEnemyDamageAnimation(animationBlender, profile)
    local animation = AnimationBlender.ANIM_IDLE_1;
    if (nil ~= profile and nil ~= profile.locomotionAnimation and nil ~= AnimationBlender[profile.locomotionAnimation]) then
        animation = AnimationBlender[profile.locomotionAnimation];
    end
    animationBlender:blend5(animation, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
end

-- Sets up an enemy's energy bar at connect: look, full energy, hidden until the first hit.
-- Puts an enemy to sleep or wakes it up.
--
-- Attention: the path follow component is NOT deactivated. AiComponent::setActivated(false) deletes the moving
-- behavior (delayed) and setActivated(true) creates a new one and clears the path, so the enemy would start over at
-- its first waypoint. BehaviorType.NONE instead lets MovingBehavior::update return at once and clears the latched
-- walking velocity, so the body simply stands still and the physics lets it fall asleep. The path and the current
-- waypoint survive, FOLLOW_PATH continues from there. Every enemy with an AiPathFollowComponent uses FOLLOW_PATH.
-- The physics component is not touched either: deactivating it waits for the physics thread (Sync) and removes the
-- body from the world.
function setEnemyAwake(enemy, awake)
    local pathFollowComponent = enemy:getAiPathFollowComponent();
    if (nil ~= pathFollowComponent) then
        local movingBehavior = pathFollowComponent:getMovingBehavior();
        if (nil ~= movingBehavior) then
            if (true == awake) then
                movingBehavior:setBehavior(BehaviorType.FOLLOW_PATH);
            else
                movingBehavior:setBehavior(BehaviorType.NONE);
            end
        end
    end

    local animationComponent = enemy:getAnimationComponentV2();
    if (nil ~= animationComponent) then
        animationComponent:setActivated(awake);
    end
end

-- The box around the waypoints of an enemy's AiPathFollowComponent, keyed by the enemy's id. Computed once: the
-- waypoints do not move. nil = the enemy has no path (then only its own position counts).
local enemyPathRanges = {};

local function getEnemyPathRange(enemy)
    local enemyId = enemy:getId();
    local range = enemyPathRanges[enemyId];
    if (nil ~= range) then
        if (false == range) then
            return nil;
        end
        return range;
    end

    range = false;
    local pathFollowComponent = enemy:getAiPathFollowComponent();
    if (nil ~= pathFollowComponent) then
        local gameObjectController = AppStateManager:getGameObjectController();
        for i = 0, pathFollowComponent:getWaypointsCount() - 1 do
            local waypoint = gameObjectController:getGameObjectFromId(pathFollowComponent:getWaypointId(i));
            if (nil ~= waypoint) then
                local position = waypoint:getPosition();
                if (false == range) then
                    range = { minX = position.x, maxX = position.x, minY = position.y, maxY = position.y };
                else
                    range.minX = math.min(range.minX, position.x);
                    range.maxX = math.max(range.maxX, position.x);
                    range.minY = math.min(range.minY, position.y);
                    range.maxY = math.max(range.maxY, position.y);
                end
            end
        end
    end

    enemyPathRanges[enemyId] = range;
    if (false == range) then
        return nil;
    end
    return range;
end

-- Distance of 'value' to the interval [minimum, maximum], 0 inside.
local function distanceToInterval(value, minimum, maximum)
    if (value < minimum) then
        return minimum - value;
    elseif (value > maximum) then
        return value - maximum;
    end
    return 0;
end

-- Whether the player is within distanceX / distanceY of the enemy itself OR of the box around its path.
--
-- Attention: the path is what makes enemies on the same path sleep and wake TOGETHER. Measured from each enemy alone,
-- the three coyotes of Level3 (one path, a few meters apart) fell asleep and woke up one after the other: the awake
-- ones walked on into the ones that were still standing frozen, and from then on all three ran their path as one
-- lump (same path, same speed, they never come apart again). The enemy's own position still counts as well, e.g. for
-- a crocodile that chased the player far away from its path.
local function isPlayerNearEnemy(enemy, playerPosition, distanceX, distanceY)
    local enemyPosition = enemy:getPosition();
    if (math.abs(playerPosition.x - enemyPosition.x) <= distanceX and math.abs(playerPosition.y - enemyPosition.y) <= distanceY) then
        return true;
    end

    local range = getEnemyPathRange(enemy);
    if (nil == range) then
        return false;
    end

    return distanceToInterval(playerPosition.x, range.minX, range.maxX) <= distanceX and distanceToInterval(playerPosition.y, range.minY, range.maxY) <= distanceY;
end

-- Called at the top of every enemy update, returns whether the enemy is awake now. The enemy script keeps the
-- result and skips the rest of its update while it is asleep. Enemies start awake: the first update puts the far
-- away ones to sleep.
-- isDead: a dead enemy is left alone, WeaponStick switched its AI off for good (BehaviorType.NONE) and waking it up
-- would let the corpse walk its path again.
function updateEnemySleep(enemy, player, isAwake, isDead, profile)
    if (true == isDead or nil == player) then
        return isAwake;
    end

    if (false == ENEMY_SLEEP.enabled or nil == profile or true ~= profile.canSleep or true == profile.isBoss) then
        if (false == isAwake) then
            setEnemyAwake(enemy, true);
        end
        return true;
    end

    local playerPosition = player:getPosition();

    if (true == isAwake) then
        if (false == isPlayerNearEnemy(enemy, playerPosition, ENEMY_SLEEP.sleepDistanceX, ENEMY_SLEEP.sleepDistanceY)) then
            setEnemyAwake(enemy, false);
            return false;
        end
        return true;
    end

    if (true == isPlayerNearEnemy(enemy, playerPosition, ENEMY_SLEEP.wakeDistanceX, ENEMY_SLEEP.wakeDistanceY)) then
        setEnemyAwake(enemy, true);
        return true;
    end
    return false;
end

function setupEnemyEnergyBar(energyBar, profile)
    energyBar:setWidth(ENEMY_ENERGY_BAR_WIDTH);
    energyBar:setHeight(ENEMY_ENERGY_BAR_HEIGHT);
    energyBar:setBorderSize(ENEMY_ENERGY_BAR_BORDER);
    energyBar:setInnerColor(ENEMY_ENERGY_BAR_FILL_COLOR);
    energyBar:setOuterColor(ENEMY_ENERGY_BAR_FRAME_COLOR);
    energyBar:setOffsetPosition(Vector3(0, profile.energyBarOffsetY, 0));
    energyBar:setMaxValue(profile.energy);
    energyBar:setCurrentValue(profile.energy);
    energyBar:setActivated(false);
end

-- Rules of the enemy combat for all enemies (enemy balance plan), see isPlayerInImpactReach and onEnemyHitForBalance in
-- PrehistoricLax.lua. The values per enemy (telegraphTime, activeTime, impactReach, poise, antiAirAfter, onlyGrounded) are in EnemyProfiles.
-- Hard changes none of these times, only the strength (DifficultyLevels).
ENEMY_COMBAT =
{
    -- Behind its middle the blow reaches only this far (the player stands in its body). Formerly both sides counted as in front.
    behindReach = 0.3,
    -- An attack started by touching its body may reach this much further than impactReach (a long body touched at its front).
    contactReachExtra = 0.5,
    -- Default of activeTime: the blow is checked every frame for so long after its impact delay.
    activeTime = 0.12,
    -- Speed of the attack clip during the wind-up (telegraphTime). 0.3 = the first part of the swing plays slowly: the warning.
    telegraphClipSpeed = 0.3,
    -- A counter (it was hit, or its poise broke) gets this part of the wind-up.
    -- Enemies were far too passive, formerly 0.5.
    counterTelegraphFactor = 0.25,
    -- Hits are forgotten after so many seconds without a hit (poise, anti-air).
    poiseWindow = 2.5,
    -- A hit while it recovers after its own blow counts this many times for the poise.
    recoverPoiseFactor = 2,
    -- The anti-air counter reaches this much higher than attackReachVertical.
    antiAirReachVertical = 1.8,
    -- Hit-stop on every landed blow on an enemy: the camera freezes for so many seconds. 0 = off.
    hitStop = 0.06,
    -- After a feint (feintEvery) it attacks for real after this pause.
    feintPause = 0.5,
    -- A hit before its blow is out breaks the attack off (onEnemyHitForBalance). After this pause it strikes back with a counter (the trade
    -- rule does not hold it back). Formerly 0.4 and only a pause: a player who kept hitting broke every wind-up off, the
    -- next wind-up came, he broke it off again ... the gorilla never got its roll out.
    interruptPause = 0.25
};

-- Enemies, keyed by the enemy's TagName. Static data only - the runtime energy of each enemy is
-- tracked by WeaponStick.lua.
--
--   level                      enemy level, used for the experience penalty
--   energy                     energy at spawn
--   strength                   energy the PLAYER loses per landed attack
--   experience                 experience the player gets for the kill (before the penalty)
--   attackImpactDelay          seconds from the attack start to the moment it hurts (0 = on contact)
--   attackDuration             length of the enemy's ANIM_ATTACK_1 clip, then back to locomotion
--   damageDuration             length of the enemy's ANIM_TAKE_DAMAGE clip, then back to locomotionAnimation
--   attackCooldown             minimum time between two attacks, measured from the attack start
--   attackReach                horizontal distance at which the attack still lands
--   attackReachVertical        vertical distance at which the attack still lands
--   playerKnockbackHorizontal  sideways velocity the player is thrown with
--   playerKnockbackUp          upward velocity the player is thrown with
--   playerKnockbackTime        how long the player is thrown away (KnockbackState)
--   deathKnockbackHorizontal   sideways velocity of the ragdoll when killed
--   deathKnockbackUp           upward velocity of the ragdoll when killed
--   deathDeleteDelay           seconds until the corpse is deleted
--   locomotionAnimation        AnimationBlender constant the enemy goes back to after an attack or a hit
--   energyBarOffsetY           height of the energy bar above the enemy's origin
--   hurtsOnTouch               optional. Hurts on every touch, again and again (the acid frog): no attack animation, no facing test.
--   isProjectile               optional. A thrown thing, not a creature: it has no attack animation
--                              and no cooldown, it simply costs the player 'strength' on contact.
--   isFinalBoss                optional. The last boss of the game, see markGameCompleted.
--   bossGroup                  optional. Several bosses that are beaten together (the two sabertooth cats): the TagNames. The game counts
--                              as finished only when every one of them is defeated, see isFinalBossTagName.
--   scriptedAttacksOnly        optional. Touching the body never hurts, the boss script deals every blow itself
--                              (BossStrikeEvent, see onBossStrike in PrehistoricLax.lua). The mammoth: the player has to be
--                              able to jump on its back and slide down.
--   frontArmor                 optional. Blows from the front are blocked (no damage, EnemyHitEvent with blocked = true),
--                              except while the enemy is vulnerable (EnemyVulnerableEvent), see WeaponStick.lua.
--   telegraphTime              optional. The wind-up: the attack clip starts slowed down (ENEMY_COMBAT.telegraphClipSpeed) for this long,
--                              then the blow comes on the same frame of the clip as without it. Missing = no wind-up.
--   activeTime                 optional. After the impact delay the blow is checked every frame for this long (default ENEMY_COMBAT.activeTime).
--   impactReach                optional. How far in FRONT of its middle the blow reaches (default attackReach). attackReach stays the
--                              distance at which its script starts the attack (EnemyNearPlayerEvent).
--   poise                      optional. After this many hits within ENEMY_COMBAT.poiseWindow it strikes back (counter).
--   antiAirAfter               optional. After this many hits in a row out of a jump it strikes upwards.
--   onlyGrounded               optional. Its blow only hurts a player on the ground (a wave): jumping over it is the dodge.
--   feintEvery                 optional. Every so many attacks the wind-up ends without a blow (feint), without the "Telegraph" sound.
--   comboCount                 optional. So many blows in a row per attack (default 1).
--   openAnimation, openTime    optional. AnimationBlender constant it plays for openTime after the last blow: it stands open, no attack.
--   frontCounter               optional. A hit from the front (it looks at the player) makes it strike back at once, with this wind-up in
--                              seconds, instead of flinching (onEnemyHitForBalance in PrehistoricLax.lua, Elephant.lua). From behind it only
--                              flinches: hitting it from behind is the way to beat it.
--   retreatTime                optional, Gorilla.lua. After every attack it runs away from the player for so long, then it comes back.
--   backoffTime                optional, Rhino.lua. After a hit it turns away for so long.
--   retreatAfterHits           optional, Coyote.lua. The hit in a row with this number makes it run away (once per series of hits).
--   canSleep                   optional. true = the enemy sleeps while the player is far away (no AI, no animation),
--                              see ENEMY_SLEEP and updateEnemySleep. Missing or false = always awake, e.g. for
--                              enemies that have to walk a long way to the player on their own.
--
-- Attention: scripts take an enemy's profile from getEnemyProfile, not from this table directly. Only that one
-- applies the difficulty to 'energy' and 'strength'.
EnemyProfiles = 
{
    Rhino = 
    {
        level = 1, energy = 10, strength = 20, experience = 10,
        attackImpactDelay = 0.25, attackDuration = 0.9, attackCooldown = 1.0, damageDuration = 0.6,
        attackReach = 1.6, attackReachVertical = 1,
        -- Enemy balance 2026-12-07: short wind-up, then the kick. After a hit it turns away for backoffTime (Rhino.lua): hit it in the back.
        -- 0.4 was far too slow (time to hit it first).
        telegraphTime = 0.2, activeTime = 0.15, backoffTime = 0.8,
        playerKnockbackHorizontal = 6.0, playerKnockbackUp = 4.0, playerKnockbackTime = 0.3,
        deathKnockbackHorizontal = 30.0, deathKnockbackUp = 30.0, deathDeleteDelay = 3.0,
        locomotionAnimation = "ANIM_WALK_NORTH",
        energyBarOffsetY = 2.0,
        canSleep = true
    },
    
    -- Same as rhino, but more energy.
    Elephant = 
    {
        level = 1, energy = 30, strength = 10, experience = 15,
        attackImpactDelay = 0.05, attackDuration = 0.9, attackCooldown = 0.8, damageDuration = 0.6,
        attackReach = 1.2, attackReachVertical = 1,
        -- Enemy balance 2026-12-07: keep away during the wind-up. Two hits in a row out of a jump: it strikes upwards.
        -- Far too easy (3 free hits while it flinched). The strategy is: attack it from BEHIND. A hit from the front makes it
        -- strike back at once (frontCounter = its wind-up): the player has to jump away right after the blow. From behind only the flinch.
        telegraphTime = 0.15, activeTime = 0.15, antiAirAfter = 2, frontCounter = 0.3,
        playerKnockbackHorizontal = 8.0, playerKnockbackUp = 6.0, playerKnockbackTime = 0.3,
        -- Formerly 50 / 40: the knockback goes as one velocity jump to the root rag bone only, the heavy limbs (mass 500) hang on it
        -- with joints, the solver tore the fresh ragdoll apart (Level31, Level2: PhysicsGuard caught bones with ~1e6 m/s).
        deathKnockbackHorizontal = 25.0, deathKnockbackUp = 20.0, deathDeleteDelay = 3.0,
        locomotionAnimation = "ANIM_RUN",
        energyBarOffsetY = 2.0,
        canSleep = false               -- the elephants run a long way to the player, asleep they never arrive
    },

    -- A bit stronger and faster than the rhino. Its attack is the rolling charge (Roll_InPlace, 1.33 s).
    Coyote = 
    {
        level = 3, energy = 50, strength = 25, experience = 20,
        attackImpactDelay = 0.1, attackDuration = 1, attackCooldown = 0.5, damageDuration = 0.6,
        attackReach = 1.6, attackReachVertical = 1,
        -- Enemy balance 2026-12-07: the retreatAfterHits-th hit in a row (within ENEMY_COMBAT.poiseWindow) makes it run away (Coyote.lua).
        -- Already after the first hit. Wind-up formerly 0.35 (too passive).
        telegraphTime = 0.2, activeTime = 0.15, retreatAfterHits = 1,
        playerKnockbackHorizontal = 7.0, playerKnockbackUp = 4.5, playerKnockbackTime = 0.35,
        deathKnockbackHorizontal = 30.0, deathKnockbackUp = 35.0, deathDeleteDelay = 3.5,
        locomotionAnimation = "ANIM_RUN",
        energyBarOffsetY = 2,
        canSleep = true
    },
    -- As strong as the coyote, but more energy, and it hunts the player (AiHuntComponent2D, tuned with its attributes).
    -- The attack is Crocodile_Kick (1 s), the hit reaction Crocodile_Damage (1 s).
    Crocodile = 
    {
        level = 3, energy = 70, strength = 20, experience = 40,
        -- Kicked far too late, the player had beaten it before. Formerly impact delay 0.2, cooldown 1.2.
        attackImpactDelay = 0.15, attackDuration = 1.1, attackCooldown = 0.8, damageDuration = 1.0,
        attackReach = 1.3, attackReachVertical = 1,
        -- Enemy balance 2026-12-07: short snap, its counter after a hit stays (Crocodile.lua). Wind-up formerly 0.3.
        -- Hit from the front it kicks back at once with the wind-up frontCounter (like the elephant): hit and get away.
        telegraphTime = 0.15, activeTime = 0.1, frontCounter = 0.1,
        playerKnockbackHorizontal = 7.0, playerKnockbackUp = 4.5, playerKnockbackTime = 0.35,
        deathKnockbackHorizontal = 30.0, deathKnockbackUp = 25.0, deathDeleteDelay = 3.5,
        locomotionAnimation = "ANIM_RUN",
        energyBarOffsetY = 2,
        canSleep = true
    },
    CrocodileRed =
    {
        level = 3, energy = 70, strength = 20, experience = 40,
        -- Kicked far too late, the player had beaten it before. Formerly impact delay 0.2, cooldown 1.2.
        attackImpactDelay = 0.15, attackDuration = 1.1, attackCooldown = 0.8, damageDuration = 1.0,
        attackReach = 1.3, attackReachVertical = 1,
        -- Enemy balance 2026-12-07: short snap, its counter after a hit stays (Crocodile.lua). Wind-up formerly 0.3.
        -- Hit from the front it kicks back at once with the wind-up frontCounter (like the elephant): hit and get away.
        telegraphTime = 0.15, activeTime = 0.1, frontCounter = 0.1,
        playerKnockbackHorizontal = 7.0, playerKnockbackUp = 4.5, playerKnockbackTime = 0.35,
        deathKnockbackHorizontal = 30.0, deathKnockbackUp = 25.0, deathDeleteDelay = 3.5,
        locomotionAnimation = "ANIM_RUN",
        energyBarOffsetY = 2,
        canSleep = false
    },
    -- Sleeps until the player comes close, roars (Success) and attacks with Roll_In_Place (1 s), see Gorilla.lua. There is no damage
    -- clip, the beginning of Failure is the hit reaction. canSleep is false: Gorilla.lua has its own sleep (Sleep animation, zzz, snoring).
    -- Hit and run. It rolls at once when the player stands next to it (no wind-up), then runs off for retreatTime and comes
    -- back for the next roll. A hit makes it stand briefly (flinch), then it chases him and strikes back. Formerly (enemy balance 2026-12-07)
    -- wind-up 0.5, two rolls (comboCount 2), chest beat 1.0 s (openAnimation) and impactReach 1.4: every hit broke the wind-up off and the
    -- player could beat it without it doing anything.
    Gorilla = 
    {
        level = 3, energy = 100, strength = 30, experience = 50,
        attackImpactDelay = 0.45, attackDuration = 1.0, attackCooldown = 1.0, damageDuration = 0.6,
        attackReach = 1.6, attackReachVertical = 1.2,
        -- Two hits in a row out of a jump: it strikes upwards.
        activeTime = 0.15, antiAirAfter = 2,
        retreatTime = 1.0,
        playerKnockbackHorizontal = 9.0, playerKnockbackUp = 5.0, playerKnockbackTime = 0.35,
        deathKnockbackHorizontal = 30.0, deathKnockbackUp = 20.0, deathDeleteDelay = 3.5,
        locomotionAnimation = "ANIM_IDLE_1",
        energyBarOffsetY = 2.2,
        canSleep = false
    },
    -- Hunts the player on the navmesh like an EMMI (AiNavChaseComponent2D, see Velociraptor.lua). Much energy, so that it is too strong
    -- at first and the player rather hides (ducking behind a block). Bites, claws and strikes with its tail one after the other
    -- (Velociraptor.lua changes the clip behind ANIM_ATTACK_1), attackDuration fits the longest of them. Damage_A / Damage_B are the
    -- hit reaction. attackReach is measured from its middle, the body is about 2.2 long. canSleep is false: it runs a long way to the player.
    Velociraptor =
    {
        level = 4, energy = 1000, strength = 40, experience = 600,
        attackImpactDelay = 0.3, attackDuration = 1.0, attackCooldown = 1.2, damageDuration = 0.6,
        attackReach = 1.6, attackReachVertical = 1.2,
        -- Enemy balance 2026-12-07: three hits in a row and it strikes back. Every third attack is a feint (wind-up without blow).
        -- Wind-up formerly 0.35.
        telegraphTime = 0.2, activeTime = 0.15, poise = 3, feintEvery = 3,
        playerKnockbackHorizontal = 9.0, playerKnockbackUp = 5.0, playerKnockbackTime = 0.35,
        deathKnockbackHorizontal = 30.0, deathKnockbackUp = 20.0, deathDeleteDelay = 3.5,
        locomotionAnimation = "ANIM_IDLE_1",
        energyBarOffsetY = 2.2,
        canSleep = false
    },
    -- Hunts the player on the navmesh like the velociraptor, but much weaker (Lion.lua, Level33). Every hit makes it run back to its place,
    -- then it comes again until it is beaten. Kicks and rolls one after the other (Lion_Kick, Lion_Roll_In_Place), Lion_Damage is the hit
    -- reaction. canSleep is false: it runs a long way through the maze.
    Lion =
    {
        -- Stubborn, but takes little energy. Formerly energy 120, strength 20.
        level = 3, energy = 240, strength = 10, experience = 70,
        attackImpactDelay = 0.3, attackDuration = 1.0, attackCooldown = 1.1, damageDuration = 0.7,
        attackReach = 1.5, attackReachVertical = 1.2,
        -- Enemy balance 2026-12-07: hit-and-run stays, three hits in a row and it strikes back. Wind-up formerly 0.4.
        telegraphTime = 0.2, activeTime = 0.15, poise = 3,
        playerKnockbackHorizontal = 7.0, playerKnockbackUp = 4.5, playerKnockbackTime = 0.35,
        deathKnockbackHorizontal = 25.0, deathKnockbackUp = 22.0, deathDeleteDelay = 3.5,
        locomotionAnimation = "ANIM_IDLE_1",
        energyBarOffsetY = 2.0,
        canSleep = false
    },
    -- Slow but totally strong and much energy
    Beaver = 
    {
        level = 3, energy = 180, strength = 60, experience = 40,
        attackImpactDelay = 0.35, attackDuration = 1.33, attackCooldown = 1.0, damageDuration = 0.8,
        attackReach = 1, attackReachVertical = 1,
        -- Enemy balance 2026-12-07: the tail slap is a wave along the ground, 2 m in front of it: jump over it (onlyGrounded).
        -- Wind-up formerly 0.45.
        telegraphTime = 0.3, activeTime = 0.2, impactReach = 2.0, onlyGrounded = true,
        playerKnockbackHorizontal = 7.0, playerKnockbackUp = 4.5, playerKnockbackTime = 0.35,
        deathKnockbackHorizontal = 30.0, deathKnockbackUp = 25.0, deathDeleteDelay = 3.5,
        locomotionAnimation = "ANIM_IDLE_1",
        energyBarOffsetY = 2,
        canSleep = true
    },

    -- First end boss. Much energy and a lot of experience, but not a damage monster: the challenge
    -- is reaching it at all, not surviving it. Its values are tuned around the window it opens after
    -- every attack (see PTERODACTYL above) - roughly seven landed hits.
    --
    -- attackDuration is the length of Air_Attack_Claw (1.33 s), damageDuration the one of
    -- Air_Damage_Light (1.33 s). attackReachVertical is generous because the boss attacks from the
    -- air and the player is below it.
    Pterodactyl =
    {
        isBoss = true,                  -- end boss: remembered when defeated, see isBossTagName
        level = 5, energy = 100, strength = 20, experience = 300,
        hurtsWhileVulnerable = false,   -- if true, then hurts on contact even in the window; false = the window is safe. 
        -- attackImpactDelay must stay short: the dive passes the player at diveSpeed (13 m/s). With 0.3 s the
        -- boss was already about 4 m past him at the impact moment and facing away, so isEnemyFacingPlayer
        -- let every dive miss. (0.3 only looked like the value for a long time: a second
        -- 'attackImpactDelay = 0.05' further down in this table overrode it, until it was removed.)
        attackImpactDelay = 0.05, attackDuration = 1.33, attackCooldown = 1.5, damageDuration = 1.33,
        attackReach = 1.8, attackReachVertical = 1.8,
        playerKnockbackHorizontal = 9.0, playerKnockbackUp = 5.0, playerKnockbackTime = 0.35,
        deathKnockbackHorizontal = 25.0, deathKnockbackUp = 10.0, deathDeleteDelay = 4.0,
        locomotionAnimation = "ANIM_WALK_NORTH",
        energyBarOffsetY = 2.0
    },

    -- The egg the pterodactyl drops. A projectile, see isProjectile: it hurts on contact and that is
    -- all it does.
    --
    -- Attention: the energy is deliberately out of reach, so an egg can never die (an EnemyDeadEvent would
    -- count it as a kill). The egg is category 'Projectile' (Level5.scene): the cudgel ignores it (Weapon |
    -- Projectile not collideable in global.scene, WeaponStick only damages category 'Enemy'), it hurts by
    -- touch only (updateProjectileHits in PrehistoricLax.lua). Projectile | Enemy is not collideable either,
    -- so it does not bounce off the pterodactyl that drops it.
    Egg =
    {
        isProjectile = true,
        level = 5, energy = 100000, strength = 20, experience = 1,
        attackImpactDelay = 0, attackDuration = 0, attackCooldown = 0, damageDuration = 0,
        attackReach = 0.5, attackReachVertical = 0.5,
        playerKnockbackHorizontal = 4.0, playerKnockbackUp = 2.5, playerKnockbackTime = 0.2,
        deathKnockbackHorizontal = 0, deathKnockbackUp = 0, deathDeleteDelay = 0,
        locomotionAnimation = "ANIM_IDLE_1",
        energyBarOffsetY = 0
    },
    -- Second end boss, Level11, see MAMMOTH above and Mammoth.lua. Big, heavy and armored in front: only blows on its back
    -- or while it stands dizzy after ramming the wall count. Its blows come from its script (scriptedAttacksOnly), 'strength'
    -- is the base the factors of MAMMOTH scale (tusk 1.0, charge 1.3, ...). The attack/damage values below are only read by
    -- generic code and are kept close to its clips.
    Mammoth =
    {
        isBoss = true,
        -- isFinalBoss moved on to the sabertooth cats of Level28.
        scriptedAttacksOnly = true,
        frontArmor = true,
        level = 6, energy = 600, strength = 30, experience = 500,
        attackImpactDelay = 0.45, attackDuration = 1.2, attackCooldown = 1.5, damageDuration = 0.35,
        attackReach = 2.0, attackReachVertical = 3.0,
        playerKnockbackHorizontal = 9.0, playerKnockbackUp = 5.0, playerKnockbackTime = 0.4,
        deathKnockbackHorizontal = 6.0, deathKnockbackUp = 3.0, deathDeleteDelay = 6.0,
        locomotionAnimation = "ANIM_WALK_NORTH",
        energyBarOffsetY = 4.2
    },
    -- The mammoth of Level26: the same animal as the boss (Mammoth.lua, MAMMOTH_WILD), but no boss. It is not remembered when beaten
    -- (comes back like every enemy), unlocks nothing and opens no gates. A bit less energy, the experience is the reason to fight it.
    MammothWild =
    {
        scriptedAttacksOnly = true,
        frontArmor = true,
        level = 6, energy = 450, strength = 30, experience = 300,
        attackImpactDelay = 0.45, attackDuration = 1.2, attackCooldown = 1.5, damageDuration = 0.35,
        attackReach = 2.0, attackReachVertical = 3.0,
        playerKnockbackHorizontal = 9.0, playerKnockbackUp = 5.0, playerKnockbackTime = 0.4,
        deathKnockbackHorizontal = 6.0, deathKnockbackUp = 3.0, deathDeleteDelay = 6.0,
        locomotionAnimation = "ANIM_WALK_NORTH",
        energyBarOffsetY = 4.2,
        canSleep = false
    },
    -- Third end boss, Level28: two sabertooth cats (Sabertooth.lua, SABERTOOTH). Two TagNames, so each cat has its own boss flag;
    -- Sabertooth2 is the same profile. Not armored, but they never stand still for long. Their blows come from the script.
    Sabertooth =
    {
        isBoss = true,
        -- isFinalBoss moved on to the brachiosaurs of Level35.
        bossGroup = { "Sabertooth", "Sabertooth2" },
        scriptedAttacksOnly = true,
        level = 7, energy = 300, strength = 30, experience = 1000,
        attackImpactDelay = 0.25, attackDuration = 0.6, attackCooldown = 1.0, damageDuration = 0.2,
        attackReach = 1.6, attackReachVertical = 1.5,
        playerKnockbackHorizontal = 10.0, playerKnockbackUp = 6.0, playerKnockbackTime = 0.35,
        deathKnockbackHorizontal = 12.0, deathKnockbackUp = 8.0, deathDeleteDelay = 4.0,
        locomotionAnimation = "ANIM_RUN",
        energyBarOffsetY = 2.2,
        canSleep = false
    },

    -- The rocks the raging mammoth shakes off the ceiling (RockSpawner in Level11). A projectile like the egg: hurts on
    -- contact, and can never die (see the egg).
    FallingRock =
    {
        isProjectile = true,
        level = 6, energy = 100000, strength = 20, experience = 1,
        attackImpactDelay = 0, attackDuration = 0, attackCooldown = 0, damageDuration = 0,
        attackReach = 0.5, attackReachVertical = 0.5,
        playerKnockbackHorizontal = 4.0, playerKnockbackUp = 2.5, playerKnockbackTime = 0.2,
        deathKnockbackHorizontal = 0, deathKnockbackUp = 0, deathDeleteDelay = 0,
        locomotionAnimation = "ANIM_IDLE_1",
        energyBarOffsetY = 0
    },
    -- Flies up and down and only hurts when the player runs into it (no EnemyNearPlayerEvent), see Toucan.lua.
    -- Two blows with the start strength. canSleep is false like for the Toucan below.
    ToucanUp =
    {
        hurtsOnTouch = true,            -- every touch hurts, see TOUCAN.touchHalfWidth and Toucan.lua
        level = 3, energy = 20, strength = 15, experience = 20,
        attackImpactDelay = 0.1, attackDuration = 0.6, attackCooldown = 1.0, damageDuration = 0.5,
        attackReach = 1.0, attackReachVertical = 1.0,
        playerKnockbackHorizontal = 6.0, playerKnockbackUp = 4.0, playerKnockbackTime = 0.3,
        deathKnockbackHorizontal = 8.0, deathKnockbackUp = 6.0, deathDeleteDelay = 3.5,
        locomotionAnimation = "ANIM_WALK_NORTH",
        energyBarOffsetY = 1.2,
        canSleep = false
    },
    -- The attacking toucan: dive-bombs the player, see TOUCAN above and Toucan.lua. attackImpactDelay must stay short,
    -- the dive passes the player at diveSpeed (see the same note at the pterodactyl). canSleep is false: it is driven by
    -- an AiLuaComponent, setEnemyAwake only knows the AiPathFollowComponent.
    Toucan =
    {
        level = 4, energy = 30, strength = 20, experience = 45,
        hurtsWhileVulnerable = false,   -- exhausted after the dive: touching it does not hurt
        attackImpactDelay = 0.05, attackDuration = 0.6, attackCooldown = 1.0, damageDuration = 0.5,
        attackReach = 1.0, attackReachVertical = 1.0,
        playerKnockbackHorizontal = 7.0, playerKnockbackUp = 4.5, playerKnockbackTime = 0.35,
        deathKnockbackHorizontal = 8.0, deathKnockbackUp = 6.0, deathDeleteDelay = 3.5,
        locomotionAnimation = "ANIM_WALK_NORTH",
        energyBarOffsetY = 1.2,
        canSleep = false
    },
    -- The acid frog, see FROG above and Frog.lua. It hurts on every touch (hurtsOnTouch: no attack animation, no facing test, like a
    -- projectile, but again and again, the i-frames of the player space the hits). A blow costs energy (energy bar) and turns it around,
    -- without energy it falls into its ragdoll, is thrown away and deleted (Frog.lua onEnemyDead). attackReach / attackReachVertical: the reach of
    -- its acid around its position, Frog.lua sends the EnemyNearPlayerEvent within it.
    Frog =
    {
        hurtsOnTouch = true,
        level = 4, energy = 60, strength = 15, experience = 60,
        attackImpactDelay = 0, attackDuration = 0, attackCooldown = 0, damageDuration = 0.3,
        attackReach = 0.7, attackReachVertical = 0.8,
        playerKnockbackHorizontal = 6.0, playerKnockbackUp = 4.0, playerKnockbackTime = 0.3,
        deathKnockbackHorizontal = 6.0, deathKnockbackUp = 9.0, deathDeleteDelay = 3.5,
        locomotionAnimation = "ANIM_IDLE_1",
        energyBarOffsetY = 1.0,
        canSleep = false
    },
    -- The mandrill (Level14), see MANDRILL above and Mandrill.lua. It only hurts with its stones (scriptedAttacksOnly: touching it does
    -- not hurt, it has no blow of its own). Killed: ragdoll (Mandrill.rag).
    Mandrill =
    {
        scriptedAttacksOnly = true,
        level = 4, energy = 80, strength = 30, experience = 100,
        attackImpactDelay = 0, attackDuration = 0, attackCooldown = 0, damageDuration = 0.5,
        attackReach = 0.8, attackReachVertical = 1.0,
        playerKnockbackHorizontal = 6.0, playerKnockbackUp = 4.0, playerKnockbackTime = 0.3,
        deathKnockbackHorizontal = 8.0, deathKnockbackUp = 6.0, deathDeleteDelay = 3.5,
        locomotionAnimation = "ANIM_IDLE_1",
        energyBarOffsetY = 1.9,
        releaseTime = 0.43,
        canSleep = false
    },
    -- The stone the mandrill throws. A projectile like the egg: hurts on contact, can never die (see the egg). Mandrill.lua removes it
    -- after the hit or on the ground.
    MandrillStone =
    {
        isProjectile = true,
        level = 4, energy = 100000, strength = 15, experience = 1,
        attackImpactDelay = 0, attackDuration = 0, attackCooldown = 0, damageDuration = 0,
        attackReach = 0.3, attackReachVertical = 0.3,
        playerKnockbackHorizontal = 4.0, playerKnockbackUp = 2.5, playerKnockbackTime = 0.2,
        deathKnockbackHorizontal = 0, deathKnockbackUp = 0, deathDeleteDelay = 0,
        locomotionAnimation = "ANIM_IDLE_1",
        energyBarOffsetY = 0
    },
    -- The spear throwing deer (Level25), see TOON_DEER above and ToonDeer.lua. It hurts with its spears and when the player runs into it
    -- (BossStrikeEvent from ToonDeer.lua, scriptedAttacksOnly: no blow of the common enemy logic).
    ToonDeer =
    {
        scriptedAttacksOnly = true,
        level = 5, energy = 110, strength = 25, experience = 150,
        attackImpactDelay = 0, attackDuration = 0, attackCooldown = 0, damageDuration = 0.5,
        attackReach = 0.9, attackReachVertical = 1.4,
        playerKnockbackHorizontal = 6.0, playerKnockbackUp = 4.0, playerKnockbackTime = 0.3,
        deathKnockbackHorizontal = 8.0, deathKnockbackUp = 6.0, deathDeleteDelay = 3.5,
        locomotionAnimation = "ANIM_IDLE_1",
        energyBarOffsetY = 2.2,
        canSleep = false
    },
    -- The spear of the deer. A projectile like the stone of the mandrill: hurts on contact, can never die. ToonDeer.lua removes it.
    ToonDeerSpear =
    {
        isProjectile = true,
        level = 5, energy = 100000, strength = 15, experience = 1,
        attackImpactDelay = 0, attackDuration = 0, attackCooldown = 0, damageDuration = 0,
        attackReach = 0.3, attackReachVertical = 0.3,
        playerKnockbackHorizontal = 5.0, playerKnockbackUp = 2.5, playerKnockbackTime = 0.2,
        deathKnockbackHorizontal = 0, deathKnockbackUp = 0, deathDeleteDelay = 0,
        locomotionAnimation = "ANIM_IDLE_1",
        energyBarOffsetY = 0
    },
    -- The stones circling around a stone block (Level14), see ORBIT_STONE above and OrbitStone.lua. Every touch hurts (hurtsOnTouch,
    -- like the acid frog). They can not be destroyed: no collision for the cudgel, and the energy is out of reach anyway.
    OrbitStone =
    {
        hurtsOnTouch = true,
        level = 4, energy = 100000, strength = 40, experience = 1,
        attackImpactDelay = 0, attackDuration = 0, attackCooldown = 0, damageDuration = 0,
        attackReach = 0.5, attackReachVertical = 0.5,
        playerKnockbackHorizontal = 6.0, playerKnockbackUp = 4.0, playerKnockbackTime = 0.3,
        deathKnockbackHorizontal = 0, deathKnockbackUp = 0, deathDeleteDelay = 0,
        locomotionAnimation = "ANIM_IDLE_1",
        energyBarOffsetY = 0,
        canSleep = false
    },
    -- The brachiosaurus in the water of Level30, see BRACHIOSAURUS above and Brachiosaurus.lua. Slow, not too hard: only blows on its
    -- HEAD count (headOnlyHeight: the cudgel at least this many metres above its feet, see WeaponStick.lua). Its blows come from its
    -- script (scriptedAttacksOnly). Size 2.0 x 3.9 x 5.1 (Level30: scale 1, the head about 1 m above the water).
    Brachiosaurus =
    {
        scriptedAttacksOnly = true,
        -- Formerly 2.3: only the head itself, hardly to hit ("ultra schwer"). 1.5 = the upper half of the body, the
        -- neck and the head: a small jump beside it or a blow from a ledge is enough, a blow from the ground at its legs is blocked.
        headOnlyHeight = 1.5,
        -- Per scene instead of headOnlyHeight (Core:getSceneName()). Level31: it stands on dry ground on the same floor as the player, not down
        -- in the water like in Level30, so a blow from the ground is at about 1 m above its feet and 1.5 blocked nearly every blow (
        -- "man trifft ihn kaum"). 0.8: body, neck and head count, only the legs are armored.
        headOnlyHeightByScene = { Level31 = 0.8 },
        level = 10, energy = 150, strength = 30, experience = 220,
        attackImpactDelay = 0, attackDuration = 2.0, attackCooldown = 2.5, damageDuration = 1.33,
        attackReach = 3.0, attackReachVertical = 4.0,
        playerKnockbackHorizontal = 9.0, playerKnockbackUp = 6.0, playerKnockbackTime = 0.35,
        deathKnockbackHorizontal = 3.0, deathKnockbackUp = 2.0, deathDeleteDelay = 4.0,
        locomotionAnimation = "ANIM_WALK_NORTH",
        energyBarOffsetY = 5.0,
        canSleep = false
    },
    -- The red pterodactyl of Level30 (PTERODACTYL2, Pterodactyl2.lua): patrols and drops eggs (EnemyProfiles.Egg) onto the player below it. One blow kills it.
    Pterodactyl2 =
    {
        level = 9, energy = 20, strength = 15, experience = 60,
        attackImpactDelay = 0.05, attackDuration = 1.33, attackCooldown = 1.5, damageDuration = 1.33,
        attackReach = 1.2, attackReachVertical = 1.2,
        playerKnockbackHorizontal = 7.0, playerKnockbackUp = 4.0, playerKnockbackTime = 0.3,
        deathKnockbackHorizontal = 15.0, deathKnockbackUp = 6.0, deathDeleteDelay = 3.0,
        locomotionAnimation = "ANIM_WALK_NORTH",
        energyBarOffsetY = 1.5,
        canSleep = false
    },
    Pterodactyl4 =
    {
        level = 9, energy = 20, strength = 15, experience = 60,
        attackImpactDelay = 0.05, attackDuration = 1.33, attackCooldown = 1.5, damageDuration = 1.33,
        attackReach = 1.2, attackReachVertical = 1.2,
        playerKnockbackHorizontal = 7.0, playerKnockbackUp = 4.0, playerKnockbackTime = 0.3,
        deathKnockbackHorizontal = 15.0, deathKnockbackUp = 6.0, deathDeleteDelay = 3.0,
        locomotionAnimation = "ANIM_WALK_NORTH",
        energyBarOffsetY = 1.5,
        canSleep = false
    },
    -- The yellow pterodactyl of Level30 (PTERODACTYL3, Pterodactyl3.lua): swoops down onto the player. Two blows kill it.
    -- attackImpactDelay short like the boss: the dive passes the player fast.
    Pterodactyl3 =
    {
        level = 9, energy = 50, strength = 20, experience = 80,
        attackImpactDelay = 0.05, attackDuration = 1.33, attackCooldown = 1.5, damageDuration = 1.33,
        attackReach = 1.4, attackReachVertical = 1.4,
        playerKnockbackHorizontal = 8.0, playerKnockbackUp = 5.0, playerKnockbackTime = 0.35,
        deathKnockbackHorizontal = 15.0, deathKnockbackUp = 6.0, deathDeleteDelay = 3.0,
        locomotionAnimation = "ANIM_WALK_NORTH",
        energyBarOffsetY = 1.5,
        canSleep = false
    },
    -- TODO (Content): profile of every new enemy kind, key = its TagName in the scene. Copy the closest kind and tune it. Pattern:
    -- <MyEnemyTagName> =
    -- {
    --     level = 4, energy = 60, strength = 30, experience = 30,
    --     attackImpactDelay = 0.35, attackDuration = 1.0, attackCooldown = 1.0, damageDuration = 0.6,
    --     attackReach = 1.5, attackReachVertical = 1,
    --     playerKnockbackHorizontal = 7.0, playerKnockbackUp = 4.5, playerKnockbackTime = 0.35,
    --     deathKnockbackHorizontal = 50.0, deathKnockbackUp = 35.0, deathDeleteDelay = 3.5,
    --     locomotionAnimation = "ANIM_RUN",
    --     energyBarOffsetY = 2,
    --     canSleep = true
    -- },
    -- A boss also gets isBoss = true; isFinalBoss = true belongs to the LAST boss only (now the brachiosaurs of Level35).
    -- A first comment of Lax on the new kind: FIRST_ENCOUNTER_SPEECHES in PrehistoricLax.lua.
};

-- The second cat of Level28: the same animal, its own TagName (own boss flag "Boss_Sabertooth2").
EnemyProfiles.Sabertooth2 = EnemyProfiles.Sabertooth;

-- Area 4 (jungle, Level39): the armoured Ankylosaurus (Ankylosaurus.lua, ANKYLOSAURUS). Much energy, it has to be hit often. Touching it
-- never hurts (scriptedAttacksOnly), its tail blows come from its script (BossStrikeEvent): strength * swipe / spin factor of ANKYLOSAURUS.
EnemyProfiles.Ankylosaurus =
{
    scriptedAttacksOnly = true,
    -- Its head is armored: blows from the front are blocked, except in its open time after a tail blow (ANKYLOSAURUS.openTime).
    frontArmor = true,
    level = 7, energy = 500, strength = 10, experience = 600,
    attackImpactDelay = 0, attackDuration = 0, attackCooldown = 0, damageDuration = 0.5,
    attackReach = 0, attackReachVertical = 0,
    playerKnockbackHorizontal = 9.0, playerKnockbackUp = 5.0, playerKnockbackTime = 0.4,
    deathKnockbackHorizontal = 0, deathKnockbackUp = 0, deathDeleteDelay = 6.0,
    locomotionAnimation = "ANIM_IDLE_2",
    energyBarOffsetY = 2.2,
    canSleep = false
};

-- The lemur on the ceiling (Level10, Level23), see LEMUR above and Lemur.lua. Its drop hurts by the touch itself (EnemyNearPlayerEvent with
-- touch, hitPlayerByTouch). On the ground it fights like a small coyote: wind-up, Roll_In_Place as its blow. Killed: ragdoll (Lemur.rag).
EnemyProfiles.Lemur =
{
    level = 3, energy = 40, strength = 15, experience = 40,
    attackImpactDelay = 0.15, attackDuration = 0.67, attackCooldown = 1.0, damageDuration = 0.4,
    attackReach = 1.0, attackReachVertical = 1.0,
    telegraphTime = 0.25, activeTime = 0.15,
    playerKnockbackHorizontal = 6.0, playerKnockbackUp = 4.0, playerKnockbackTime = 0.3,
    deathKnockbackHorizontal = 8.0, deathKnockbackUp = 9.0, deathDeleteDelay = 3.5,
    locomotionAnimation = "ANIM_IDLE_1",
    energyBarOffsetY = 1.5,
    canSleep = false
};

-- Fourth end boss, Level35: three brachiosaurs in the pits of the arena (BrachioBoss.lua, BRACHIO_BOSS). Three TagNames, so each head has its
-- own boss flag. Only blows on the HEAD count (headOnlyHeight), and only while it is above the floor (ENEMY_SHIELDED). Its blows are the
-- fireballs of the script (scriptedAttacksOnly, BossStrikeEvent).
EnemyProfiles.BrachioBoss =
{
    isBoss = true,
    -- The LAST boss of the game so far (moved on from the sabertooth cats): only when all three heads are defeated, see bossGroup and
    -- isFinalBossTagName. Attention: move it on to the next last boss.
    isFinalBoss = true,
    bossGroup = { "BrachioBoss", "BrachioBoss2", "BrachioBoss3" },
    scriptedAttacksOnly = true,
    headOnlyHeight = 2.6,
    level = 10, energy = 300, strength = 25, experience = 1000,
    attackImpactDelay = 0, attackDuration = 0, attackCooldown = 0, damageDuration = 0.35,
    attackReach = 0, attackReachVertical = 0,
    playerKnockbackHorizontal = 7.0, playerKnockbackUp = 5.0, playerKnockbackTime = 0.35,
    deathKnockbackHorizontal = 0, deathKnockbackUp = 0, deathDeleteDelay = 4.0,
    locomotionAnimation = "ANIM_IDLE_1",
    energyBarOffsetY = 6,
    canSleep = false
};
EnemyProfiles.BrachioBoss2 = EnemyProfiles.BrachioBoss;
EnemyProfiles.BrachioBoss3 = EnemyProfiles.BrachioBoss;

-- Level42, the stampede (TRexChase.lua, HerdParasaurolophus.lua, TREX_CHASE): the herd and the T-Rex can not be fought, they only hurt.
-- Their blows come from their scripts as BossStrikeEvent (scriptedAttacksOnly): touching does nothing by itself, the cudgel parries nothing.
-- Category "Herd", not "Enemy": no energy bar, no weapon hits, no first encounter comment.
-- 50 for a parasaurolophus ("Er sollte nicht getroffen werden!"). The T-Rex 50 too (500 was dead at once).
EnemyProfiles.Parasaurolophus =
{
    scriptedAttacksOnly = true,
    level = 1, energy = 1000, strength = 50, experience = 0,
    attackImpactDelay = 0, attackDuration = 0, attackCooldown = 0, damageDuration = 0,
    attackReach = 0, attackReachVertical = 0,
    playerKnockbackHorizontal = 9.0, playerKnockbackUp = 6.0, playerKnockbackTime = 0.35,
    deathKnockbackHorizontal = 0, deathKnockbackUp = 0, deathDeleteDelay = 0,
    locomotionAnimation = "ANIM_RUN",
    energyBarOffsetY = 3.0,
    canSleep = false
};

EnemyProfiles.TRex =
{
    scriptedAttacksOnly = true,
    level = 10, energy = 5000, strength = 50, experience = 0,
    attackImpactDelay = 0, attackDuration = 0, attackCooldown = 0, damageDuration = 0,
    attackReach = 0, attackReachVertical = 0,
    playerKnockbackHorizontal = 12.0, playerKnockbackUp = 8.0, playerKnockbackTime = 0.4,
    deathKnockbackHorizontal = 0, deathKnockbackUp = 0, deathDeleteDelay = 0,
    locomotionAnimation = "ANIM_RUN",
    energyBarOffsetY = 8.0,
    canSleep = false
};

-- Level42, the hypnotized Emma (EMMA_FIGHT, Level42/EmmaFightLevel42.lua): she can not be beaten (the energy never runs out, no energy bar,
-- no experience), Lax has to push her into the water. Her blows go the normal way (EnemyNearPlayerEvent, wind-up with the "Telegraph"
-- sound = whoosh). attackDuration is about the length of her punch and kicks.
EnemyProfiles.EmmaHypnotized =
{
    level = 5, energy = 1000000, strength = 20, experience = 0,
    attackImpactDelay = 0.45, attackDuration = 1.0, attackCooldown = 0.8, damageDuration = 0.45,
    attackReach = 1.5, attackReachVertical = 1.2,
    telegraphTime = 0.15, activeTime = 0.15,
    playerKnockbackHorizontal = 7.0, playerKnockbackUp = 4.5, playerKnockbackTime = 0.35,
    deathKnockbackHorizontal = 0, deathKnockbackUp = 0, deathDeleteDelay = 0,
    locomotionAnimation = "ANIM_IDLE_1",
    energyBarOffsetY = 2.0,
    canSleep = false
};

---------------------------------------------------------------------------------------------------
-- Difficulty
--
-- The first run is always NORMAL. Whoever has finished the game once (defeated the boss with 'isFinalBoss'
-- in EnemyProfiles) unlocks HARD for his player name, and the menu asks at every new game from then on.
--
-- The difficulty of a run lives in the global values: it survives every scene change and is part of the save
-- game, so a loaded game keeps it. Save games from before there was a difficulty are NORMAL.
---------------------------------------------------------------------------------------------------

DIFFICULTY_NORMAL = "Normal";
DIFFICULTY_HARD = "Hard";
DIFFICULTY_VALUE_NAME = "Difficulty";

-- Factors per difficulty, applied by getEnemyProfile:
--   energy     enemy energy at spawn
--   strength   energy the PLAYER loses per landed enemy attack
-- Experience is not scaled: a harder game does not level the player up faster.
DifficultyLevels =
{
    Normal = { energy = 1.0, strength = 1.0 },
    Hard   = { energy = 1.6, strength = 1.5 }
};

function getDifficulty()
    local value = AppStateManager:getGameProgressModule():getGlobalValue(DIFFICULTY_VALUE_NAME);
    if (nil == value or nil == DifficultyLevels[value:getValueString()]) then
        return DIFFICULTY_NORMAL;
    end
    return value:getValueString();
end

function setDifficulty(difficulty)
    if (nil == difficulty or nil == DifficultyLevels[difficulty]) then
        difficulty = DIFFICULTY_NORMAL;
    end
    AppStateManager:getGameProgressModule():setGlobalStringValue(DIFFICULTY_VALUE_NAME, difficulty);
end

-- Scaled copies of the profiles, one per difficulty and enemy. EnemyProfiles itself is never changed, so the
-- factors can never be applied twice.
local scaledEnemyProfiles = {};

-- The profile of an enemy with the current difficulty applied. Use this instead of EnemyProfiles[tagName].
function getEnemyProfile(tagName)
    local profile = EnemyProfiles[tagName];
    if (nil == profile) then
        return nil;
    end

    local difficulty = getDifficulty();
    local factors = DifficultyLevels[difficulty];
    if (1.0 == factors.energy and 1.0 == factors.strength) then
        return profile;
    end

    local key = difficulty .. "_" .. tagName;
    local scaled = scaledEnemyProfiles[key];
    if (nil == scaled) then
        scaled = {};
        for name, value in pairs(profile) do
            scaled[name] = value;
        end
        scaled.energy = math.floor(profile.energy * factors.energy + 0.5);
        scaled.strength = math.floor(profile.strength * factors.strength + 0.5);
        scaledEnemyProfiles[key] = scaled;
    end
    return scaled;
end

-- true when every boss of the group of 'profile' (bossGroup, the two sabertooth cats) is defeated, or 'profile' has no group. The
-- flag of the one that just died is already set (setBossDefeated comes first in onEnemyDead). The flags directly, so it works in
-- the editor too.
function isBossGroupDefeated(profile)
    if (nil == profile or nil == profile.bossGroup) then
        return true;
    end
    for i = 1, #profile.bossGroup do
        if (false == isWorldFlagSet("Boss_" .. profile.bossGroup[i])) then
            return false;
        end
    end
    return true;
end

-- Experience for killing the enemy 'tagName'. A group of bosses (the two sabertooth cats) gives nothing for the first ones: the
-- level up would fill the energy and raise the strength in the middle of the fight, and the second cat was no danger any more.
-- The last one of the group gives the experience of the whole group at once. The flags of the others stay set when the player
-- dies or loads in between, so the sum still comes with the last cat.
function getExperienceForKillTagName(tagName, playerLevel)
    local profile = EnemyProfiles[tagName];
    if (nil == profile) then
        return 0;
    end
    if (nil == profile.bossGroup) then
        return getExperienceForKill(profile, playerLevel);
    end
    if (false == isBossGroupDefeated(profile)) then
        return 0;
    end
    local experience = 0;
    for i = 1, #profile.bossGroup do
        local memberProfile = EnemyProfiles[profile.bossGroup[i]];
        if (nil ~= memberProfile) then
            experience = experience + getExperienceForKill(memberProfile, playerLevel);
        end
    end
    return experience;
end

-- See REPEAT_KILL_*: the experience of a kill of 'tagName' after the repeat factor, and the kill is counted. 0 when it is ground too often.
function applyRepeatKillFactor(tagName, experience)
    local profile = EnemyProfiles[tagName];
    if (nil == profile or true == profile.isBoss or nil ~= profile.bossGroup or experience <= 0) then
        return experience;
    end

    local gameProgressModule = AppStateManager:getGameProgressModule();
    local sceneName = Core:getSceneName() or "";
    local killsKey = "Kills_" .. sceneName .. "_" .. tagName;
    local freeKey = "KillsFree_" .. sceneName .. "_" .. tagName;

    local killsValue = gameProgressModule:getGlobalValue(killsKey);
    local kills = (nil ~= killsValue) and killsValue:getValueNumber() or 0;

    local freeValue = gameProgressModule:getGlobalValue(freeKey);
    local free = 0;
    if (nil ~= freeValue) then
        free = freeValue:getValueNumber();
    else
        -- First kill of this type in this scene: all of them are still there (the killed one is deleted delayed).
        local count = 0;
        for _, _ in pairs(AppStateManager:getGameObjectController():getGameObjectsFromTagName(tagName)) do
            count = count + 1;
        end
        free = math.max(REPEAT_KILL_FREE_MIN, count);
        gameProgressModule:setGlobalNumberValue(freeKey, free);
    end

    gameProgressModule:setGlobalNumberValue(killsKey, kills + 1);

    if (kills < free) then
        return experience;
    end
    local factor = REPEAT_KILL_FACTOR ^ (kills - free + 1);
    if (factor < REPEAT_KILL_MIN_FACTOR) then
        log("[PrehistoricLax] Kill " .. toString(kills + 1) .. " of '" .. tagName .. "' in " .. sceneName .. ": no experience any more (grinding).");
        return 0;
    end
    return math.floor(experience * factor + 0.5);
end

function isFinalBossTagName(tagName)
    local profile = EnemyProfiles[tagName];
    if (nil == profile or true ~= profile.isFinalBoss) then
        return false;
    end
    -- A group of bosses (the two sabertooth cats): only the last one of them finishes the game.
    return isBossGroupDefeated(profile);
end

-- 'Finished the game once' is a file of its own per player in the folder of the save games, NOT a global value:
-- the global values are part of a run and are cleared by every new run. Only deletePlayer removes the file.
COMPLETED_FILE_SUFFIX = "_completed";

function getCompletedFilePath(playerName)
    return getSavePath(playerName .. COMPLETED_FILE_SUFFIX, SAVE_INDEX_ENDING);
end

function hasCompletedGame(playerName)
    if (nil == playerName or "" == playerName) then
        return false;
    end

    local file = io.open(getCompletedFilePath(playerName), "r");
    if (nil == file) then
        return false;
    end
    file:close();
    return true;
end

function isHardUnlocked(playerName)
    return true == hasCompletedGame(playerName);
end

---------------------------------------------------------------------------------------------------
-- Highscores
--
-- The finished runs of ALL players on this computer, one line per run in the folder of the save games:
-- name;seconds;coins;difficulty;date;meters
-- (meters = walked distance, missing in lines of older versions -> 0). Every finished run is checked (not only the first one of a
-- player), see markGameCompleted. Only the runs that are among the best HIGHSCORE_COUNT by time OR by coins OR by distance are kept. The credits show both lists (CreditsState.cpp), right after the final boss Lax says a new record, see announceHighscore.
---------------------------------------------------------------------------------------------------
HIGHSCORE_FILE_NAME = "highscores";
HIGHSCORE_COUNT = 5;

function getHighscoreFilePath()
    return getSavePath(HIGHSCORE_FILE_NAME, SAVE_INDEX_ENDING);
end

-- All kept runs as tables { name, seconds, coins, difficulty, date, meters }. Broken lines are skipped.
function readHighscores()
    local entries = {};
    local lines = readLines(getHighscoreFilePath());
    for i = 1, #lines do
        local name, seconds, coins, difficulty, date, meters = string.match(lines[i], "^([^;]*);([^;]*);([^;]*);([^;]*);([^;]*);([^;]*)$");
        if (nil == name) then
            -- A line of an older version, without the distance.
            name, seconds, coins, difficulty, date = string.match(lines[i], "^([^;]*);([^;]*);([^;]*);([^;]*);([^;]*)$");
            meters = "0";
        end
        seconds = tonumber(seconds);
        coins = tonumber(coins);
        meters = tonumber(meters) or 0;
        if (nil ~= name and "" ~= name and nil ~= seconds and nil ~= coins) then
            entries[#entries + 1] = { name = name, seconds = seconds, coins = coins, difficulty = difficulty, date = date, meters = meters };
        end
    end
    return entries;
end

local function writeHighscores(entries)
    local lines = {};
    for i = 1, #entries do
        local entry = entries[i];
        lines[#lines + 1] = entry.name .. ";" .. tostring(math.floor(entry.seconds)) .. ";" .. tostring(math.floor(entry.coins)) .. ";" ..
            tostring(entry.difficulty) .. ";" .. tostring(entry.date) .. ";" .. tostring(math.floor(entry.meters or 0));
    end
    writeLines(getHighscoreFilePath(), lines);
end

-- Fastest first. The same time: the older run stays in front.
local function isFasterRun(a, b)
    if (a.seconds ~= b.seconds) then
        return a.seconds < b.seconds;
    end
    return tostring(a.date) < tostring(b.date);
end

-- Most coins first. The same coins: the faster run stays in front.
local function hasMoreCoins(a, b)
    if (a.coins ~= b.coins) then
        return a.coins > b.coins;
    end
    return isFasterRun(a, b);
end

-- The longest way first. The same distance: the faster run stays in front.
local function hasWalkedFurther(a, b)
    local aMeters = a.meters or 0;
    local bMeters = b.meters or 0;
    if (aMeters ~= bMeters) then
        return aMeters > bMeters;
    end
    return isFasterRun(a, b);
end

local function getTopRuns(entries, isBetter)
    local sorted = {};
    for i = 1, #entries do
        sorted[i] = entries[i];
    end
    table.sort(sorted, isBetter);

    local top = {};
    for i = 1, math.min(HIGHSCORE_COUNT, #sorted) do
        top[i] = sorted[i];
    end
    return top;
end

-- The best HIGHSCORE_COUNT runs by time. Entries: optional, else they are read from the file.
function getBestTimes(entries)
    return getTopRuns(entries or readHighscores(), isFasterRun);
end

-- The best HIGHSCORE_COUNT runs by coins. Entries: optional, else they are read from the file.
function getMostCoins(entries)
    return getTopRuns(entries or readHighscores(), hasMoreCoins);
end

-- The best HIGHSCORE_COUNT runs by walked distance. Entries: optional, else they are read from the file.
function getLongestDistances(entries)
    return getTopRuns(entries or readHighscores(), hasWalkedFurther);
end

-- 1234.6 -> "1.2 km", 87.3 -> "87 m". For the record line and the log.
function formatWalkedDistance(meters)
    meters = math.floor(meters or 0);
    if (meters >= 1000) then
        return string.format("%.1f km", meters / 1000);
    end
    return tostring(meters) .. " m";
end

local function findRank(list, entry)
    for i = 1, #list do
        if (list[i] == entry) then
            return i;
        end
    end
    return nil;
end

-- Adds the run that has just been finished and keeps only the best ones. Returns the place in the times, in the coins and in the
-- distance list (nil if the run did not make it), e.g. for a 'New record!' later on.
function recordHighscore()
    local entries = readHighscores();
    local run =
    {
        name = getPlayerName(),
        seconds = math.floor(Session.playTime or 0),
        coins = math.floor(getPlayerAttributeNumber("Coins") or 0),
        difficulty = getDifficulty(),
        date = os.date("%Y-%m-%d"),
        meters = math.floor(getPlayerAttributeNumber("WalkedDistance") or 0)
    };
    entries[#entries + 1] = run;

    local bestTimes = getBestTimes(entries);
    local mostCoins = getMostCoins(entries);
    local longestDistances = getLongestDistances(entries);

    local kept = {};
    for i = 1, #entries do
        if (nil ~= findRank(bestTimes, entries[i]) or nil ~= findRank(mostCoins, entries[i]) or nil ~= findRank(longestDistances, entries[i])) then
            kept[#kept + 1] = entries[i];
        end
    end
    writeHighscores(kept);

    local timeRank = findRank(bestTimes, run);
    local coinsRank = findRank(mostCoins, run);
    local distanceRank = findRank(longestDistances, run);
    log("[init] Highscore of " .. run.name .. ": " .. formatPlayTime(run.seconds) .. " (place " .. tostring(timeRank) .. "), " ..
        tostring(run.coins) .. " coins (place " .. tostring(coinsRank) .. "), " .. formatWalkedDistance(run.meters) .. " (place " .. tostring(distanceRank) .. ").");
    return timeRank, coinsRank, distanceRank;
end

-- Called when the final boss is defeated, see onEnemyDead in PrehistoricLax.lua. Only in the real game: testing
-- the boss in the editor must not unlock anything and is no highscore.
-- Returns the place of the run in the times, the coins and the distance list (nil if it did not make it, all nil in the editor),
-- see announceHighscore in PrehistoricLax.lua.
function markGameCompleted()
    if (false == Core:isGame()) then
        do return end;
    end

    -- Every finished run counts for the highscores, also the second one of a player.
    local timeRank, coinsRank, distanceRank = recordHighscore();
    -- The end of the game is as safe as a save point, see ACHIEVEMENTS.
    commitAchievementStats();

    local playerName = getPlayerName();
    if (true == hasCompletedGame(playerName)) then
        return timeRank, coinsRank, distanceRank;
    end

    local file = io.open(getCompletedFilePath(playerName), "w");
    if (nil == file) then
        log("[init] Could not write '" .. getCompletedFilePath(playerName) .. "'.");
        return timeRank, coinsRank, distanceRank;
    end
    file:write("Completed " .. os.date("%Y-%m-%d_%H-%M-%S") .. " on " .. getDifficulty() .. "\n");
    file:close();

    log("[init] " .. playerName .. " has finished the game - HARD is unlocked.");
    return timeRank, coinsRank, distanceRank;
end


---------------------------------------------------------------------------------------------------
-- Achievements
--
-- Like 'finished the game once' (COMPLETED_FILE_SUFFIX) they belong to the PLAYER, not to a run: a file of its own per player in the
-- folder of the save games, <name>_achievements.txt, one "key=value" per line:
--   CoinsCollectedTotal=1234                     a counter (stat) that only rises, over all runs
--   Achievement_Collector=2026-12-01_18-30-00    unlocked, with the date
-- Only deletePlayer removes the file.
--
-- Counters: addAchievementStat counts in the run first (AchievementData.runStats) and only a save point (saveGame) or the end of the game
-- (markGameCompleted) writes it into the file. A death goes back to the last save point and the coins collected since then lie in the level
-- again (setCoinCollected is part of the save game too), so they must not count twice: loadGame and startNewRun throw the run counts away.
-- The threshold of an achievement looks at file + run, so it unlocks in the moment the 5000th coin is picked up; an unlocked achievement
-- stays, also after a death.
--
-- Steam: there is no Steamworks wrapper in the engine yet. Every unlock writes "[Achievements] Steam: <steamId>" into the log, and the file
-- keeps all unlocks and counters, so the game can hand them over to Steam later (SetAchievement / SetStat with steamId / steamStat).
--
-- Lax says the unlock as soon as nobody talks (updateAchievementAnnouncement in PrehistoricLax.lua), with the golden sparkles.
---------------------------------------------------------------------------------------------------
ACHIEVEMENTS =
{
    fileSuffix = "_achievements",
    -- Key prefix of an unlocked achievement in the file: Achievement_<id>.
    flagPrefix = "Achievement_",
    -- Seconds between the moment (coin, purchase) and Lax saying it, so the pickup or the shop line has its own moment.
    announceDelay = 1.2,
    -- {title} is the translated title of the achievement.
    announceLine = "Achievement unlocked: {title}!",

    -- id:         key in the file (Achievement_<id>) and for unlockAchievement
    -- steamId:    the API name of the achievement on Steam (Steamworks app admin), for later
    -- title:      what Lax says (German.txt)
    -- stat:       optional: the counter (addAchievementStat) that unlocks it ...
    -- threshold:  ... as soon as it reaches this value
    -- Without a stat something else unlocks it with unlockAchievement(id), e.g. a purchase (achievement = "<id>" of a shop item).
    list =
    {
        { id = "Collector", steamId = "ACH_SCAVENGER", title = "Scavenger", stat = "CoinsCollectedTotal", threshold = 5000 },
        { id = "Sword", steamId = "ACH_SWORD", title = "Pricey, but sharp" }
    },

    -- The counters (Steam stats later), only these are written into the file.
    -- CoinsCollectedTotal: every coin ever collected (coins + gold sack), the wallet (attribute Coins) does not matter, spending keeps it.
    stats =
    {
        { name = "CoinsCollectedTotal", steamStat = "STAT_COINS_TOTAL" }
    }
};

-- The cache of the file of the current player (init.lua runs several times per scene, so 'or').
--   playerName:     whose file is cached, nil = not read yet
--   values:         everything of the file (key -> string)
--   runStats:       counted since the last save point (stat name -> number), not in the file yet
--   announcements:  titles Lax still has to say
AchievementData = AchievementData or { playerName = nil, values = {}, runStats = {}, announcements = {} };

function getAchievementFilePath(playerName)
    return getSavePath(playerName .. ACHIEVEMENTS.fileSuffix, SAVE_INDEX_ENDING);
end

function findAchievement(id)
    for i = 1, #ACHIEVEMENTS.list do
        if (ACHIEVEMENTS.list[i].id == id) then
            return ACHIEVEMENTS.list[i];
        end
    end
    return nil;
end

-- Reads the file of the current player once. Another player (the menu can switch) reads his own file.
local function loadAchievements()
    local playerName = getPlayerName();
    if (AchievementData.playerName == playerName) then
        do return end;
    end

    AchievementData.playerName = playerName;
    AchievementData.values = {};
    AchievementData.runStats = {};

    local lines = readLines(getAchievementFilePath(playerName));
    for i = 1, #lines do
        local key, value = string.match(lines[i], "^([^=]+)=(.*)$");
        if (nil ~= key) then
            AchievementData.values[key] = value;
        end
    end
end

local function writeAchievements()
    local lines = {};
    for i = 1, #ACHIEVEMENTS.stats do
        local name = ACHIEVEMENTS.stats[i].name;
        lines[#lines + 1] = name .. "=" .. tostring(math.floor(tonumber(AchievementData.values[name]) or 0));
    end
    for i = 1, #ACHIEVEMENTS.list do
        local key = ACHIEVEMENTS.flagPrefix .. ACHIEVEMENTS.list[i].id;
        if (nil ~= AchievementData.values[key]) then
            lines[#lines + 1] = key .. "=" .. AchievementData.values[key];
        end
    end
    writeLines(getAchievementFilePath(AchievementData.playerName), lines);
end

function isAchievementUnlocked(id)
    loadAchievements();
    return nil ~= AchievementData.values[ACHIEVEMENTS.flagPrefix .. id];
end

-- The value of a counter: what the file has plus what the run counted since the last save point.
function getAchievementStat(name)
    loadAchievements();
    return (tonumber(AchievementData.values[name]) or 0) + (AchievementData.runStats[name] or 0);
end

-- Unlocks an achievement for good (written right away, it is rare) and lets Lax say it. Returns true, if it is new.
function unlockAchievement(id)
    local achievement = findAchievement(id);
    if (nil == achievement) then
        log("[Achievements] Unknown achievement '" .. tostring(id) .. "', see ACHIEVEMENTS.list.");
        return false;
    end
    if (true == isAchievementUnlocked(id)) then
        return false;
    end

    AchievementData.values[ACHIEVEMENTS.flagPrefix .. id] = os.date("%Y-%m-%d_%H-%M-%S");
    writeAchievements();

    local announcements = AchievementData.announcements;
    announcements[#announcements + 1] = achievement.title;

    log("[Achievements] " .. AchievementData.playerName .. " unlocked '" .. id .. "'. Steam: " .. achievement.steamId);
    return true;
end

-- Counts a counter up (e.g. +1 per coin) and unlocks every achievement whose threshold it reaches now. Only in the run, see
-- commitAchievementStats.
function addAchievementStat(name, amount)
    loadAchievements();
    AchievementData.runStats[name] = (AchievementData.runStats[name] or 0) + (amount or 1);

    local value = getAchievementStat(name);
    for i = 1, #ACHIEVEMENTS.list do
        local achievement = ACHIEVEMENTS.list[i];
        if (achievement.stat == name and value >= achievement.threshold) then
            unlockAchievement(achievement.id);
        end
    end
end

-- A save point (saveGame) or the end of the game: the counts of the run go into the file.
function commitAchievementStats()
    loadAchievements();
    local changed = false;
    for name, amount in pairs(AchievementData.runStats) do
        if (0 ~= amount) then
            AchievementData.values[name] = tostring(math.floor((tonumber(AchievementData.values[name]) or 0) + amount));
            changed = true;
        end
    end
    AchievementData.runStats = {};

    if (true == changed) then
        writeAchievements();
        log("[Achievements] Saved for " .. AchievementData.playerName .. ": coins collected in total " .. tostring(getAchievementStat("CoinsCollectedTotal")));
    end
end

-- A death back to the save point or a new run: the counts since the last save point are gone, see above. An achievement unlocked in that
-- time stays, Lax still says it in the next scene.
function discardAchievementRunStats()
    AchievementData.runStats = {};
end

-- deletePlayer: the file goes, and the cache, if it was his.
function forgetAchievements(playerName)
    os.remove(getAchievementFilePath(playerName));
    if (AchievementData.playerName == playerName) then
        AchievementData.playerName = nil;
        AchievementData.values = {};
        AchievementData.runStats = {};
        AchievementData.announcements = {};
    end
end

-- The next title Lax has to say (and it is taken from the list), nil if none.
function takeAchievementAnnouncement()
    return table.remove(AchievementData.announcements, 1);
end


---------------------------------------------------------------------------------------------------
-- Click2Point
--
-- The four verb buttons of the status bar (Take, Use, Pull, Talk) always act on the point of
-- interest the player is standing in front of. What that is, is decided purely by the TAG NAME of
-- the game object, so a new object needs no new code here - only an entry in the table below.
--
-- The buttons do NOT blink at a point of interest: the player is supposed to puzzle, and that only
-- works if trying things out is part of it. Which is why every wrong verb has an answer of its own
-- instead of simply doing nothing.
---------------------------------------------------------------------------------------------------

CLICK2POINT =
{
    -- How far the player may stand away from a point of interest. The horizontal reach is the
    -- important one in a 2.5D jump n run, the vertical one only keeps the floor above from counting.
    reach = 2.2,
    reachVertical = 2.0,

    -- The categories that are searched for points of interest. Collected ONCE per scene, see
    -- collectPointsOfInterest in PrehistoricLax.lua.
    -- "Fellow": characters to talk to, e.g. Emma in Level5.
    -- "Object": things to lift and throw (the crates), see CARRY. Without a TagName they are called "Carryable", see getInteractionTag.
    -- With a TagName (e.g. Pumpkin) they need their own entry in CLICK2POINT_INTERACTIONS with Use = { action = "carryObject" }.
    poiCategories = { "Mechanics", "PointOfInterest", "Fellow", "Object" },

    -- Speech timing: a base time plus a bit per character, so no sentence needs its own duration and
    -- a long one still stays readable.
    speechBaseTime = 1.2,
    speechTimePerCharacter = 0.025,
    speechMaxTime = 7.0,

    -- The verbs, exactly the names of the MyGUIButtonComponents without the "Button" ending.
    verbs = { "Take", "Use", "Pull", "Talk", "Read", "Look" }
};

-- Big verb buttons for the finger on the Steam Deck: a tap on the verb buttons of the bar opens them big right there, see VerbPopup in
-- PrehistoricLax.lua. The buttons are Popup<Verb>Button in global.scene. All sizes relative to the screen (0..1).
VERB_POPUP =
{
    -- The same order as in the bar: first row, second row.
    layout = { { "Read", "Take", "Pull" }, { "Look", "Use", "Talk" } },
    buttonWidth = 0.13,
    buttonHeight = 0.09,
    buttonSpacing = 0.012,
    -- The middle of the verb buttons in the bar, the big ones open centred above it.
    centerX = 0.67,
    -- Where the lowest row ends (bottom edge of the screen = 1).
    bottom = 0.985
};

-- What is possible where. The key is the TagName of the point of interest, then the verb.
--
--   action = "..."   does something, see performAction in PrehistoricLax.lua
--   speech = "..."   the player says this and nothing happens
--   lines  = { ... } the player says these one after another (one speech bubble each) and nothing happens
--
-- 'Look' describes what the player stands in front of. A game object with its own text in LOOK_TEXTS (by NAME) says that one
-- instead of the text of its TagName here.
--
-- A verb that is missing here lands in CLICK2POINT_REFUSALS, so only the interesting answers have to
-- be written out.
CLICK2POINT_INTERACTIONS =
{
    Lever =
    {
        Pull = { action = "pullLever" },
        Take = { speech = "The lever is bolted into the rock. It stays where it is." },
        Use  = { speech = "I have nothing that would fit on a lever. Pulling it should do." },
        Talk = { speech = "A lever is a bad listener." },
        Look = { speech = "A lever, sticking out of the rock. It is practically begging to be pulled." }
    },

    LockYellow =
    {
        Use  = { action = "unlock" },
        Pull = { speech = "It does not budge. This one wants a key, not muscle." },
        Take = { speech = "The lock is part of the gate." },
        Talk = { speech = "The lock says nothing. Locks rarely do." },
        Look = { speech = "A lock with a yellow frame. Somewhere around here there must be a yellow key." }
    },

    LockRed =
    {
        Use  = { action = "unlock" },
        Pull = { speech = "It does not budge. This one wants a key, not muscle." },
        Take = { speech = "The lock is part of the gate." },
        Talk = { speech = "The lock says nothing. Locks rarely do." },
        Look = { speech = "A red lock. Red usually means danger. Or a red key. Hopefully the key." }
    },

    -- Anything lying around that carries an InventoryItemComponent: shoes, the flower, keys.
    Pickup =
    {
        Take = { action = "takeItem" },
        Use  = { speech = "First I should pick it up." },
        Pull = { speech = "Pulling will not help here." },
        Talk = { speech = "It does not answer. Which is a relief, really." },
        Look = { speech = "Something lies there. It looks useful. Most things do, until you have to carry them." }
    },

    -- Meat: fills the energy completely. Like the life item it lies in the category Item, but is taken with 'Take' (see
    -- CLICK2POINT_TAKE_ITEM_TAGS) and not by walking into it.
    Energy =
    {
        Take = { action = "takeEnergy" },
        Use  = { speech = "First I should pick it up." },
        Pull = { speech = "Pulling will not help here." },
        Talk = { speech = "Meat does not talk. Luckily." },
        Look = { lines = { "A juicy piece of meat. My stomach is growling already.", "Fresh enough. Stone Age fresh, anyway." } }
    },

    -- Life item: raises the max energy for good. It lies in the category Item, but is taken with 'Take' (see
    -- CLICK2POINT_TAKE_ITEM_TAGS) and not by walking into it.
    MaxEnergyPlus =
    {
        Take = { action = "takeEnergy" },
        Use  = { speech = "First I should pick it up." },
        Pull = { speech = "Pulling will not help here." },
        Talk = { speech = "It is glowing. But it does not talk." },
        Look = { lines = { "A glowing heart. It beats all by itself.", "Just looking at it makes me feel stronger. Taking it would surely work even better." } }
    },

    -- The sack of gold at the left end of the secret tunnel of Level36: GOLD_SACK_COINS coins, gone for good, see takeEnergyItem.
    GoldSack =
    {
        Take = { action = "takeEnergy" },
        Use  = { speech = "First I should pick it up." },
        Pull = { speech = "Heavy! Better I just take it." },
        Talk = { speech = "It clinks when I talk to it. Promising." },
        Look = { lines = { "A fat old sack. Something is shining through the holes.", "Gold! Someone hid a whole fortune down here." } }
    },

    -- The golden Buddha in the shack of Level27 (behind the door that F E E D on the piano unlocks): Lax becomes a monk, see MONK and
    -- takeEnergyItem in PrehistoricLax.lua.
    Buddha =
    {
        Take = { action = "takeEnergy" },
        Use  = { speech = "Rubbing his belly brings luck. But taking him along brings more." },
        Pull = { speech = "He sits quite firmly. Enlightened people are hard to move." },
        Talk = { lines = { "Hello, golden one. How is it going?", "...", "He just smiles. Wise guy." } },
        Look = { lines = { "A golden Buddha. Very relaxed. Not a single wrinkle of worry.", "I bet he never lost his temper, not even with a sabertooth cat." } }
    },

    -- A scroll of mindfulness (e.g. Level31): only a monk takes it, then he can heal MONK.scrollBonus more per level, see MONK.
    Mindfulness =
    {
        Take = { action = "takeMindfulness" },
        Use  = { speech = "First I should pick it up." },
        Pull = { speech = "Pulling will not help here." },
        Talk = { speech = "It does not talk. It wants to be read in silence." },
        Look = { lines = { "A scroll. 'Mindfulness', it says on the outside.", "Sounds like something for monks. Or for very calm cavemen." } }
    },

    -- The blue scroll of mindfulness (Level33): only a monk takes it, then his inner peace flows back in the same level, see MONK.refillTime.
    MindfulnessBlue =
    {
        Take = { action = "takeMindfulness" },
        Use  = { speech = "First I should pick it up." },
        Pull = { speech = "Pulling will not help here." },
        Talk = { speech = "It does not talk. It wants to be read in silence." },
        Look = { lines = { "A blue scroll. 'Mindfulness, part two', it says.", "Part one was already hard work. Sitting still, I mean." } }
    },

    -- Lightning bolt: one level up at once, whatever the experience is (see takeEnergyItem in PrehistoricLax.lua). It lies in the
    -- category Item, but is taken with 'Take' (see CLICK2POINT_TAKE_ITEM_TAGS) and not by walking into it.
    LevelUp =
    {
        Take = { action = "takeEnergy" },
        Use  = { speech = "First I should pick it up." },
        Pull = { speech = "Pulling will not help here." },
        Talk = { speech = "It crackles. That is probably a 'no'." },
        -- With the amulet of perception Lax thinks twice (PERCEPTION_HINTS.LevelUp), see performAction "lookLevelUp".
        Look = { action = "lookLevelUp", defaultLines = { "A little lightning bolt. My hair is standing up already.", "They say lightning never strikes twice. So I had better take it now." } }
    },

    -- A save point: 'Use' saves. It is found by its NAME (see SAVEPOINTS), not by a TagName, see isSavepoint in PrehistoricLax.lua.
    Savepoint =
    {
        Use  = { action = "save" },
        Take = { speech = "A bubble in my bag? It would just pop." },
        Pull = { speech = "There is nothing to grab. It is a bubble." },
        Talk = { speech = "It hums along with the music. Emma said I should press 'Use'." },
        Read = { speech = "No instructions on it. Emma said: 'Use'. I trust Emma." },
        Look = { speech = "A shimmering bubble. Emma says it remembers where I have been. Clever bubble." }
    },

    -- A stone plate with a tip for the player: 'Read' reads it out loud, see PLATE_TEXTS.
    -- It lies in the category Item (see CLICK2POINT_TAKE_ITEM_TAGS), but has no physics, so walking into it does nothing.
    Information =
    {
        Read = { action = "readPlate" },
        Take = { speech = "It weighs more than I do. And it is nailed to a post. Stone Age security." },
        Use  = { speech = "Use a plate? I could serve dinner on it. A very big dinner." },
        Pull = { speech = "It does not budge. Whoever built this did not want it read anywhere else." },
        Talk = { speech = "Hello, plate. ... It only talks when somebody reads it." },
        Look = { speech = "A stone plate with letters carved into it. 'Read' would be the obvious idea." }
    },

    -- Someone to talk to. The line itself comes from the speech bubble of the NPC, not from here.
    Npc =
    {
        Talk = { action = "talkToNpc" },
        Take = { speech = "I am fairly sure that is not allowed." },
        Use  = { speech = "Using people. What a thought." },
        Pull = { speech = "Pulling at strangers never ends well." },
        Read = { speech = "I am not good at reading people. Talking works better." },
        Look = { speech = "Someone who looks like they have something to say." }
    },

    -- The mirror in Level4 (Mirror_0, category PointOfInterest).
    Mirror =
    {
        Look = { lines = { "Mirror, mirror on the wall, who is the fairest of them all?", "...", "Ahh, forget it." } },
        Use  = { speech = "I could fix my hair. ... No. The hair stays wild." },
        Pull = { speech = "Those wooden beams hold it tight. Good. Mirrors and me do not mix well." },
        Take = { speech = "It is bolted to the wall. And seven years of bad luck are not worth it." },
        Talk = { speech = "Hello, handsome. ... It only repeats what I do. Rude." },
        Read = { speech = "Everything in there is written backwards. 'xaL'. Hey, that is me!" }
    },
    -- A treasure chest with a code lock (Level10, Treasure). 'Use' opens the number pad, see GEOCACHES and NumpadState.
    TreasureChest =
    {
        Use  = { action = "openChest" },
        Take = { speech = "Too heavy for my bag. And too heavy for my back." },
        Pull = { speech = "The lid does not move. Three little stone wheels with numbers hold it shut." },
        Talk = { speech = "Open sesame! ... Worth a try." },
        Read = { speech = "Three stone wheels, zero to nine. Somewhere I have seen three numbers... in a mirror, maybe?" },
        Look = { lines = { "A treasure chest with a lock of three stone wheels.", "It wants three numbers. I wonder where I saw some." } }
    },

    -- Anything of the category Object without a TagName: crates, barrels. 'Use' lifts it (with ABILITY_CARRY), see CARRY.
    Carryable =
    {
        Use  = { action = "carryObject" },
        Take = { speech = "That does not fit into my bag." },
        Pull = { speech = "Pushing works better. I just walk against it." },
        Talk = { speech = "Crates are not much for conversation." },
        Read = { speech = "Nothing written on it. Not even 'fragile'." },
        Look = { speech = "A sturdy thing made of wood. It would make a fine missile." }
    },
    -- The pumpkin in Level10 (Category Object, TagName Pumpkin). Carried and thrown like a crate, see CARRY.
    Pumpkin =
    {
        Use  = { action = "carryObject" },
        Take = { speech = "It does not fit into my bag. And it would squash my lunch." },
        Pull = { speech = "Pulling the stem? Then I have a stem and still a pumpkin." },
        Talk = { lines = { "Trick or treat?", "...", "It just grins at me. Creepy." } },
        Read = { speech = "Somebody carved a face into it. No letters, only teeth." },
        Look = { lines = { "A pumpkin with a carved grin. Halloween already?", "Nobody has invented Halloween yet. Somebody is way ahead of their time." } }
    },
    -- The piano (PianoBody, category PointOfInterest, TagName Piano). 'Use' plays it, see PIANO and PianoState.
    Piano =
    {
        Use  = { action = "playPiano" },
        Take = { speech = "A whole organ in my bag? My back says no." },
        Pull = { speech = "It is heavier than it looks. And it looks heavy." },
        Talk = { speech = "Hello, organ. ... It only answers in notes." },
        Read = { speech = "No letters on it. Only black and white keys." },
        Look = { lines = { "An organ. Or a piano. Somebody carried it all the way into the desert.", "Twelve keys. Maybe I should play something." } }
    },
    -- A teleporter (the portal, category PointOfInterest, TagName Teleporter). 'Use' shows the targets, see TELEPORTERS and PlayerTeleport.lua.
    Teleporter =
    {
        Use  = { action = "useTeleporter" },
        Take = { speech = "A whole stone ring in my bag? It would take ME apart first." },
        Pull = { speech = "I am not pulling on something that can take me apart." },
        Talk = { lines = { "Hello? Anybody on the other side?", "...", "Only humming. Typical." } },
        Read = { speech = "Strange symbols all around the ring. Seven of them. No, wait. Eight?" },
        Look = { lines = { "A ring of stone, humming and shimmering.", "The elder calls it a Stargate. I call it a molecule mixer." } }
    },
    -- The podest in the pyramid (category PointOfInterest, TagName CrystalPodest). The crystal (CrystalOrbItem) is used on it,
    -- see CLICK2POINT_USE_ITEM and PYRAMID_PUZZLES.
    CrystalPodest =
    {
        Use  = { action = "useCrystalPodest" },
        Take = { speech = "It is part of the floor. The pyramid would come along." },
        Pull = { speech = "It does not budge. Built for eternity." },
        Talk = { speech = "Hello, podest. ... Stone does not small talk." },
        Read = { speech = "A sun with rays, carved all around. And a hollow on top." },
        Look = { lines = { "A podest right under the big cannon.", "Whatever sits on top of it feeds that thing." } }
    },
    -- The round socket in the wall (TagName DiskSocket). The coin (GearItem) goes in, 'Use' then turns it, see DialState.
    DiskSocket =
    {
        Use  = { action = "useDiskSocket" },
        Take = { speech = "It is a hole. I cannot take a hole." },
        Pull = { speech = "Nothing to grab. Just a round hollow." },
        Talk = { speech = "Anybody in there? ... Only my echo." },
        Read = { speech = "Notches all around, like on a clock. Somebody counted something here." },
        Look = { lines = { "A round socket in the wall with notches all around.", "Left, right... but how often?" } }
    },
    -- Luizius' day/night machine in Level39 (category PointOfInterest, TagName DarkMachine). 'Use' turns the wheel, see DARK_MACHINE
    -- and Level39/DarkMachine.lua (what it says depends on day / dark / restored).
    DarkMachine =
    {
        Use  = { action = "useDarkMachine" },
        Take = { speech = "A whole machine in my bag? The wheel alone is bigger than me." },
        Pull = { speech = "It squeaks. But it does not move. Not by pulling." },
        Talk = { speech = "Hello, machine. ... It only squeaks back." },
        Read = { speech = "Strange signs on it. A sun and a moon. And a wheel in between." },
        Look = { lines = { "A wooden machine with a big wheel. A sun on one side, a moon on the other.", "Who builds something like that in the jungle?" } }
    },
    -- Agathe's wheel riddle in Level40 (the three wheels, category PointOfInterest, TagName WheelPuzzle). 'Use' grabs the wheel in front of
    -- Lax, left / right turn it, see WHEEL_PUZZLES and Level40/WheelPuzzle.lua.
    WheelPuzzle =
    {
        Use  = { action = "useWheelPuzzle" },
        Take = { speech = "It is set into the box. And far too heavy for my bag." },
        Pull = { speech = "Pulling does nothing. I have to grab it and turn it." },
        Talk = { speech = "Turn yourself, wheel! ... No? Then I will do it." },
        Read = { speech = "No letters. Only a piece of a picture on each wheel." },
        Look = { lines = { "Whoa, what is that?", "Agathe must have come up with this again. She is really crazy about riddles.", "Well then, let's get started." } }
    },
    -- The chest of the wheel riddle (category PointOfInterest, TagName WheelChest). 'Use' opens it.
    WheelChest =
    {
        Use  = { action = "useWheelPuzzle" },
        Take = { speech = "Too heavy for my bag. What is inside is enough." },
        Pull = { speech = "The lid opens upwards. 'Use' should do." },
        Talk = { speech = "Thank you, Agathe. ... Wherever you are." },
        Read = { speech = "A little wheel is carved on the lid. Agathe, for sure." },
        Look = { lines = { "A treasure chest. That was the prize of the riddle!" } }
    },
    -- TODO (Content): a new kind of point of interest (TagName). Its category must be in CLICK2POINT.poiCategories, an action
    -- needs a branch in performAction (PrehistoricLax.lua). Missing verbs answer from CLICK2POINT_REFUSALS. Pattern:
    -- <MyTagName> =
    -- {
    --     Use  = { action = "<myAction>" },
    --     Take = { speech = "<Why Lax does not take it>" },
    --     Pull = { speech = "<...>" },
    --     Talk = { speech = "<...>" },
    --     Read = { speech = "<...>" },
    --     Look = { speech = "<What Lax sees>" }
    -- },
};

-- Said when the verb does nothing at this spot, or when there is nothing in front of the player at
-- all. Picked at random, so trying things out does not sound like a broken record.
CLICK2POINT_REFUSALS =
{
    Take =
    {
        "I can not take this.",
        "That stays where it is.",
        "Not everything that is loose belongs in my bag."
    },
    Use =
    {
        "I can not use this.",
        "That does not fit anywhere.",
        "Using it on what, exactly?"
    },
    Pull =
    {
        "There is nothing to pull here.",
        "Pulling that would only look silly.",
        "It does not move. And it is not supposed to."
    },
    Talk =
    {
        "No answer. As expected.",
        "Talking to that would be a new low."
    },
    Read =
    {
        "There is nothing to read here.",
        "No letters. Not even a doodle.",
        "I would read it, if it said anything."
    },
    Look =
    {
        "Nothing special about it.",
        "I have seen more exciting rocks.",
        "Looks like... a thing. Yes. Definitely a thing."
    }
};

-- Talk with nothing in front of the player: the hero talks to himself. Pure flavour - and a hint
-- that the button does work.
CLICK2POINT_TALK_LINES =
{
    "Talking to myself again. Classic.",
    "Somewhere here there must be a way on.",
    "If my mother could see me now. Hunting crystals in a cave.",
    "The air smells of old stone and older bones.",
    "I should have brought more food.",
    "Hello? ... Nothing. Good.",
    "Whoever built this place had a strange sense of humour.",
    "One day I will tell this story and nobody will believe a word.",
    "Quiet. Too quiet, really.",
    "Right. Think, Lax. Think."
};

-- Look with nothing in front of the player: he looks around. Pure flavour as well.
CLICK2POINT_LOOK_LINES =
{
    "Rocks. More rocks. And over there... yes, rocks.",
    "Nice view. If you like danger.",
    "Somewhere out there a dinosaur is watching me. I can feel it.",
    "Nothing to see here. Moving on.",
    "The sky looks big today. Bigger than yesterday, I think.",
    "Not a single crystal in sight. Typical.",
    "If I squint, it almost looks like home."
};

-- 'Look' texts of single game objects. Key: the game object NAME, value: the captions, one speech bubble each (at most about
-- 120 characters). They come before the 'Look' of the TagName in CLICK2POINT_INTERACTIONS. Everything else (plates, meat, hearts, ...)
-- simply uses the 'Look' of its TagName.
-- The game object must be a point of interest (category in CLICK2POINT.poiCategories, a save point or a tag in
-- CLICK2POINT_TAKE_ITEM_TAGS).
LOOK_TEXTS =
{
    -- The red trapdoor in the CEILING of Level25 (the way up to Level26).
    Lock_Level25_Red =
    {
        "A door with a red lock... in the ceiling. Who builds a door that opens upwards?",
        "Probably somebody who never had to climb through it. Or a very tall caveman."
    },
    -- The same trapdoor seen from above (Level26).
    Lock_Level26_Red =
    {
        "The red trapdoor. Below it is the deep pool of the deer. I know the way already."
    },
    -- The red door at the bottom right of Level28 (the way to Level29).
    Lock_Level28_Red =
    {
        "A red lock. And the red key was right there on the pedestal. Somebody planned this."
    },
    ShoesSpeed =
    {
        "Boots with little lightning bolts painted on them.",
        "They look fast. Even just standing there."
    },
    BlackBelt =
    {
        "A black belt. Real kung fu masters wear one of those.",
        "Not that I need it. But it would look good on me."
    },
    CrateItem =
    {
        "A small wooden crate, turning over the open chest.",
        "Strange treasure. It looks like it wants to be carried."
    },
    SpeedrunElder =
    {
        "Our village elder, my master! He always pulls the strings behind the scenes. What is he doing here?"
    },
    -- The easter egg: Emma sings like in the cartoon with the little mole. The hint for the second melody of the piano (PIANO.ducklings).
    EmmaLevel12 =
    {
        "There is Emma! And what is she singing there?",
        "Tralla lala... that sounds familiar. That was from a cartoon with a little mole! Haha!",
        "If I had a piano now, I would love to play 'All My Little Ducklings'!"
    },
    Perception =
    {
        "What is that? A stone disc with an eye in it...",
        "It is looking at me. Wherever I go, it is looking at me."
    },
    DivingGoggles =
    {
        "Goggles with round glass eyes. Somebody has been diving here before me.",
        "Or a very big frog lost them."
    },
    EmmaLevel5 =
    {
        "Emma. Smart, brave and the only one around here who does not want to eat me.",
        "I should not stare. ... Too late, she noticed."
    },
    EmmaLevel38 =
    {
        "Emma, in front of her own shop. A real business woman now.",
        "I hope she gives a discount to old friends."
    },
    ShoesSlide =
    {
        "Shoes with smooth bone runners under the soles.",
        "Made for sliding. Agathe thinks of everything."
    },
    -- TODO (Content): 'Look' texts of the next special objects (game object NAME). Pattern:
    -- <MyGameObjectName> =
    -- {
    --     "<First bubble>",
    --     "<Second bubble>"
    -- },
};

-- 'Look' at a creature: with no point of interest in front of the player, 'Look' talks about the nearest creature listed here (key: TagName)
-- within LOOK_ENEMY_RANGE_X/Y. For creatures, that should not comment at the first meeting (FIRST_ENCOUNTER_SPEECHES in
-- PrehistoricLax.lua), because the bubble would hide the danger, e.g. the stones of the mandrill.
LOOK_ENEMY_RANGE_X = 12.0;
LOOK_ENEMY_RANGE_Y = 6.0;
LOOK_ENEMY_TEXTS =
{
    Mandrill =
    {
        "A mandrill with a stone in its hand. Cute face... no. It is aiming at me!"
    },
    ToonDeer =
    {
        "A deer with a spear. It does not aim at me, it aims where I will be. Jump at the last moment!"
    },
    Ankylosaurus =
    {
        "An ankylosaurus. Armour everywhere and a club on its tail. When it swings that tail, I had better jump!"
    },
    MammothWild =
    {
        "Another mammoth! Nobody forces me to fight it...",
        "...but all that experience. And its back still looks like a slide."
    },
    Sabertooth =
    {
        "Two sabertooth cats. With teeth like daggers.",
        "Standing still is a bad idea. Keep moving, hit them when they land!"
    },
    Sabertooth2 =
    {
        "Two sabertooth cats. With teeth like daggers.",
        "Standing still is a bad idea. Keep moving, hit them when they land!"
    },
    Brachiosaurus =
    {
        "A giant with a neck like a tree. It stands in the water and only its head looks out.",
        "Its legs are like pillars, hitting them is pointless. The head... I have to jump for the head!"
    },
    BrachioBoss =
    {
        "Heads coming out of the holes in the floor! And they spit fire!",
        "Dodge the fireballs, and when a head stays up... bonk it!"
    },
    BrachioBoss2 =
    {
        "Heads coming out of the holes in the floor! And they spit fire!",
        "Dodge the fireballs, and when a head stays up... bonk it!"
    },
    BrachioBoss3 =
    {
        "Heads coming out of the holes in the floor! And they spit fire!",
        "Dodge the fireballs, and when a head stays up... bonk it!"
    },
    Pterodactyl2 =
    {
        "A red pterodactyl. Smaller than the one at home, but it carries eggs. Not for breakfast."
    },
    Pterodactyl3 =
    {
        "A yellow pterodactyl. It circles... and then it dives. Duck? No: hit it when it comes down!"
    },
    Lion =
    {
        "A lion. One good blow and it runs home to its mommy.",
        "But I bet it comes back. Again and again. Until I finish it off."
    },
    EmmaHypnotized =
    {
        "Emma... her eyes look so strange.",
        "Someone has done something to her. I must not hurt her!"
    },
    -- TODO (Content): 'Look' texts of the next creatures (TagName). Pattern:
    -- <MyTagName> = { "<First bubble>", "<Second bubble>" },
};

-- 'Look' at big scenery that is no point of interest, e.g. the giant tree in Level27. Key: the NAME of the game object. The player stands in front
-- of it, when he is at most 'rangeX' beside its position and between 'belowY' below and 'aboveY' above it (a tree: its whole trunk).
-- Checked before the creatures of LOOK_ENEMY_TEXTS, only when there is no point of interest in front of the player.
LOOK_SCENERY_TEXTS =
{
    GiantTree_0 =
    {
        rangeX = 3.0, belowY = 7.0, aboveY = 64.0,
        lines =
        {
            "Wow, what a huge tree. I thought I was in the desert section. Why is such a huge tree growing here?",
            "I do not understand what Luizius is doing. He seems to be crazy!"
        }
    },
    -- The cave painting under water in the crawl space of Level25, next to the left lever: the hint for the lever puzzle (LEVER_PUZZLES).
    CavePainting_Level25 =
    {
        rangeX = 1.6, belowY = 3.0, aboveY = 0.5,
        lines =
        {
            "Cave paintings. A little man pulls the right lever. One line.",
            "Then he walks all the way to the left one. Two lines.",
            "Then back to the right one. Three lines, and a lightning above him.",
            "And here he pulls the same one twice. Big cross, he cries. Right, left, right then."
        }
    },
    -- TODO (Content): <GameObjectName> = { rangeX = ..., belowY = ..., aboveY = ..., lines = { "<First bubble>", "<Second bubble>" } },
};

-- 'Look' in front of a HeavyBrick (TagName or category HeavyBrick, e.g. 'Platform Block_21' in Level2) as long as the player does not have the
-- strong cudgel (ABILITY_STRONG_CUDGEL) and the brick is not smashed yet. Distances from the brick's position, like LOOK_SCENERY_TEXTS.
LOOK_HEAVY_BRICK =
{
    rangeX = 3.0, belowY = 2.5, aboveY = 3.0,
    lines =
    {
        "Seems like a wall to crush.",
        "But my club is too weak for it."
    }
};

-- Items of the category Item, that are no pickups to walk into but points of interest for the verbs ('Take' for meat and
-- life, 'Read' for the stone plates). Key: TagName.
-- Also the doors with a key lock (TagName YellowKey or RedKey): they are in the category Item too, see CLICK2POINT_LOCKS.
CLICK2POINT_TAKE_ITEM_TAGS = { Energy = true, MaxEnergyPlus = true, LevelUp = true, Information = true, YellowKey = true, RedKey = true, Buddha = true,
                               Mindfulness = true, MindfulnessBlue = true, GoldSack = true };
-- TODO (Content): a new TagName of the category Item that is used with a verb instead of walking into it. Pattern: ..., <MyTagName> = true };

-- What the stone plates say, read out loud by the player with 'Read' (see ReadState in PrehistoricLax.lua).
--   key:   the NAME of the plate game object (category Item, TagName Information)
--   value: the lines, one speech bubble each. Longer than about 120 characters gets cut by speechMaxTime.
-- A plate that is not listed here reads PLATE_TEXT_FALLBACK. A new plate needs nothing but a game object and an entry here.
PLATE_TEXTS =
{
    -- Next to the golden Buddha in the shack (Level27), see MONK.
    Plate_Level27_Buddha =
    {
        "'Whoever carries the golden one becomes a monk.'",
        "'Bow down and stay bowed. Every second brings back a little bit of life.'",
        "'But inner peace runs dry. Twenty breaths per place, then you must wander on.'",
        "'And once it ran dry, it needs five minutes to flow again. Wandering faster does not help.'",
        "'Signed: a very relaxed monk. Currently bowing.'",
        "Healing by bowing? Mom always said good manners pay off."
    },
    -- Next to the amulet of perception (Level17), see ABILITY_PERCEPTION.
    Plate_Level17_Perception =
    {
        "'The eye of the valley. Whoever wears it feels hunters in the back of the neck. Even before the hunters know it themselves.'",
        "'It also shows how much life is left in your enemies. Useful. Rude, but useful.'",
        "'It also whispers good advice. Most of it you will ignore anyway.'",
        "'Side effects: paranoia, a funny feeling in the belly, the urge to look behind every rock.'"
    },
    -- Next to the diving goggles (LevelS2), see DIVING.
    Plate_LevelS2_DivingGoggles =
    {
        "'Diving goggles. Put them on with 'Use', or they are just a funny necklace.'",
        "'Without them: 45 seconds of air, then you are fish food. With them: breathe like a carp. Do not ask how.'",
        "'The goggles fog up when you change the area. Put them on again. Every time. Yes, every time.'"
    },
    -- Next to the lightning bolt (Level21), see the TagName LevelUp.
    Plate_Level21_LightningBolt =
    {
        "'Bottled lightning. Touch it and you are one level wiser at once, no matter how little you knew before.'",
        "'Not suitable for bathing. Not suitable for hair styling either. Ask Lax.'",
        "'Valid only once. Lightning never strikes twice. That is the rule, we checked.'"
    },
    -- At the canyon with the slider Slider_2 (Level36), the sliders there drive back and forth on their own.
    Plate_Level36_RideShare =
    {
        "'Ride share stop. Please wait here in front of the abyss until your ride arrives.'",
        "'Do not try to walk across. The abyss has very bad reviews.'",
        "'No ticket needed. Tips are not accepted. Screaming is allowed.'"
    },
    -- The riddle of the sun wheel in the pyramid (LevelX1 for now): PI, see PYRAMID_PUZZLES.
    Plate_LevelX1_SunDisk =
    {
        "'The circle hides a number that never ends. Its width fits around it three times and a bit.'",
        "'Turn the sun wheel by this number, digit for digit, the first six only.'",
        "'The first to the right, the next to the left, and so on. Then press the stone.'"
    },
    Plate_Level1_Controls =
    {
        "'Welcome to the Stone Age. Population: you, a few humans and way too many dinosaurs.'",
        "'Walk with {MOVE}. Jump with {JUMP}. Bonk things with {ATTACK_1}.'",
        "'This plate is not edible. We checked.'"
    },
    -- The riddle for the speedrun elder in Level4 (the level of the windmills), see SPEEDRUN_ELDER (maxPlayTime).
    Plate_Level1_Speedrun =
    {
        "'Who outruns the sun twice, finds the old one where the wind drives the wheels.'",
        "'The sun does not wait. Neither does he.'"
    },
    Plate_Level1_Verbs =
    {
        "'Stuck? Press {INVENTORY}. Up come the verbs: Take, Use, Pull, Talk, Read and Look.'",
        "'Stand in front of something and pick a verb. Lax does it. Or explains why not.'",
        "'In a hurry? {USE} is Use. No detour through the verbs.'",
        "'Press {INVENTORY} again to walk on. Standing around is for stones. Like this one.'"
    },
    Plate_Level1_Enemies =
    {
        "'Warning: rhinos ahead. Rhinos can not read. You can. Use that advantage.'",
        "'Bonk them with {ATTACK_1} until they rethink their life choices.'",
        "'The bar at the bottom is your energy. No energy, no Lax.'"
    },
    Plate_Level2_Meat =
    {
        "'Meat ahead! Stand in front of it and pick Take.'",
        "'It fills your energy up completely. Vegetarians: sorry, it is the Stone Age.'"
    },
    Plate_Level3_Thorns =
    {
        "'Thorns are pointy. Scientists are still trying to find out why.'",
        "'Jump over them. Sitting on them is not recommended.'"
    },
    Plate_Level3_Savepoint =
    {
        "'The bubble next to this plate is a save point. Stand in front of it and pick Use.'",
        "'If a dino flattens you, you wake up right there. A bit confused, but in one piece.'"
    },
    Plate_Level5_Lever =
    {
        "'Levers want to be pulled. Pick Pull - or simply press {ATTACK_1} in front of one.'",
        "'Pull them all. Nobody counts. Probably.'"
    },
    Plate_Level9_Danger =
    {
        "'Attention! Explorers with a hat and a whip were seen here. Running. Very fast. Screaming.'",
        "'Not everything that lies in the grass up there is just lying around. Some things are waiting.'",
        "'Keep your eyes open. And your legs warm.'",
        "'Signed: a coyote. Genius. Self-proclaimed. Beep beep.'"
    },
    -- Level40: the sign at the jetty in front of the first boat
    Plate_Level40_Boat =
    {
        "'Ferry to the other shore. Step in, it sails by itself.'",
        "'Walking forward pushes it faster. Walking back brakes it.'",
        "'Do NOT touch the water. Somebody poured something into it.'"
    },
    -- Level40: on the island with the save point
    Plate_Level40_Island =
    {
        "'Rest a moment. The next boat waits on the other side of the island.'",
        "'Fish jumping at you? Duck, or jump over them!'"
    },
    -- TODO (Content): texts of the next stone plates (Level4, Level6, Level7, Level8, ...). Key: the NAME of the plate game object
    -- (category Item, TagName Information). One line = one speech bubble, at most about 120 characters. Pattern:
    -- Plate_Level7_<Topic> =
    -- {
    --     "'<First line>'",
    --     "'<Second line>'"
    -- },
};

PLATE_TEXT_FALLBACK =
{
    "Hm. The letters are worn away. Something about a dinosaur and a pancake?"
};

-- Buttons in texts: a plate line may name a button with a tag, e.g. "Jump with {JUMP}." The tag is the name of the action (NOWA_A_JUMP,
-- NOWA_A_ATTACK_1, NOWA_A_USE, NOWA_A_INVENTORY, ...), it shows the button or key that is mapped to it right now (options, mapping tab):
-- the gamepad button when the last input came from a gamepad (also the Steam Deck), else the key. {MOVE} is the stick or the walking keys.
-- Lines with a tag get no voice: the text differs with each mapping, there is no fitting OGG file (the bubble babbles as before).
-- Translations/German.txt has the line WITH its tags (EN: ... {JUMP} ... / DE: ... {JUMP} ...), see resolveButtonTags.
-- Names as printed on the pads. The engine says Select / Start, Xbox pads and the Deck say View / Menu. On the Deck the shoulder buttons are L1 / R1.
BUTTON_TAG_PAD_NAMES =
{
    Select = "View",
    Start = "Menu",
    None = "(no button)"
};
BUTTON_TAG_DECK_NAMES =
{
    LB = "L1",
    RB = "R1",
    LT = "L2",
    RT = "R2",
    Select = "View",
    Start = "Menu",
    None = "(no button)"
};
-- Key names of the engine (InputDeviceModule keyNames) that read badly in a sentence. Single letters stay as they are.
BUTTON_TAG_KEY_NAMES =
{
    Return = "Enter",
    Space = "Space",
    ["L-Shift"] = "Left Shift",
    ["R-Shift"] = "Right Shift",
    ["L-Control"] = "Left Ctrl",
    ["R-Control"] = "Right Ctrl",
    Up = "Arrow Up",
    Down = "Arrow Down",
    Left = "Arrow Left",
    Right = "Arrow Right",
    [""] = "(no key)"
};

-- The shown name of one tag ("JUMP" -> "A" or "Space"), already in the language of the player.
function getButtonTagName(tag, inputDeviceComponent, useJoyStick)
    if ("MOVE" == tag) then
        if (true == useJoyStick) then
            return tr("the stick");
        end
        local left = inputDeviceComponent:getStringFromMappedKey(inputDeviceComponent:getMappedKey(NOWA_A_LEFT));
        local right = inputDeviceComponent:getStringFromMappedKey(inputDeviceComponent:getMappedKey(NOWA_A_RIGHT));
        if ("Left" == left and "Right" == right) then
            return tr("the arrow keys");
        end
        return tr("the keys") .. " " .. left .. "/" .. right;
    end

    local action = _G["NOWA_A_" .. tag];
    if (nil == action) then
        return "{" .. tag .. "}";
    end

    if (true == useJoyStick) then
        local name = inputDeviceComponent:getStringFromMappedButton(inputDeviceComponent:getMappedButton(action));
        local names = BUTTON_TAG_PAD_NAMES;
        if (true == Core:isSteamDeck()) then
            names = BUTTON_TAG_DECK_NAMES;
        end
        return tr(names[name] or name);
    end

    local key = inputDeviceComponent:getStringFromMappedKey(inputDeviceComponent:getMappedKey(action));
    return tr(BUTTON_TAG_KEY_NAMES[key] or key);
end

-- Translates the line first (German.txt has it with the tags), then puts the buttons in. A line without a tag comes back unchanged
-- (still English, the speech bubble translates it itself and finds its voice).
function resolveButtonTags(text, inputDeviceComponent)
    if (nil == text or nil == inputDeviceComponent or nil == string.find(text, "{", 1, true)) then
        return text;
    end
    local useJoyStick = true == inputDeviceComponent:isLastInputFromJoyStick();
    local resolved = string.gsub(tr(text), "{([%u%d_]+)}", function(tag)
        return getButtonTagName(tag, inputDeviceComponent, useJoyStick);
    end);
    return resolved;
end

-- Characters of the category Fellow have their name as TagName (e.g. Emma), but are talked to like every other NPC.
CLICK2POINT_INTERACTIONS.Emma = CLICK2POINT_INTERACTIONS.Npc;
CLICK2POINT_INTERACTIONS.Agathe = CLICK2POINT_INTERACTIONS.Npc;
CLICK2POINT_INTERACTIONS.Elder = CLICK2POINT_INTERACTIONS.Npc;
-- TODO (Content): every new character of the category Fellow (TagName = its name) needs this line. Pattern:
-- CLICK2POINT_INTERACTIONS.<MyFellowName> = CLICK2POINT_INTERACTIONS.Npc;

-- Doors with a key lock: category Item, TagName YellowKey or RedKey. They are handled exactly like the locks.
CLICK2POINT_INTERACTIONS.YellowKey = CLICK2POINT_INTERACTIONS.LockYellow;
CLICK2POINT_INTERACTIONS.RedKey = CLICK2POINT_INTERACTIONS.LockRed;

-- Which key fits which lock. The key is the TagName of the lock, 'item' the resource name in the
-- inventory, exactly as it is written in the inventory xml.
CLICK2POINT_LOCKS =
{
    LockYellow = { item = "YellowKeyItem", speech = "The yellow key fits. It really fits!" },
    LockRed    = { item = "RedKeyItem",    speech = "The red key turns. Something heavy moves behind the wall." },
    -- The doors (category Item), see CLICK2POINT_INTERACTIONS.YellowKey
    YellowKey  = { item = "YellowKeyItem", speech = "The yellow key fits. It really fits!" },
    RedKey     = { item = "RedKeyItem",    speech = "The red key turns. Something heavy moves behind the wall." },
    -- TODO (Content): a new key colour needs a lock and a door entry here, the resource in the inventory xml and in
    -- INVENTORY_RESOURCE_NAMES, the TagName in CLICK2POINT_TAKE_ITEM_TAGS and an alias in CLICK2POINT_INTERACTIONS. Pattern:
    -- LockBlue = { item = "BlueKeyItem", speech = "<What Lax says>" },
    -- BlueKey  = { item = "BlueKeyItem", speech = "<What Lax says>" },
};

-- 'Use' with an item that was picked in the inventory: first the item, then 'Use' in front of the target.
--   key:   the TagName of the target (Emma, a door, ...), then the resource name of the item as in InventoryItemsPrehistoricLax.xml
--   speech = "..."   the player says this
--   action = "..."   does something, see performAction in PrehistoricLax.lua
--   consume = true   the item is gone afterwards
-- A pair that is not listed here does what 'Use' always does at this target, so the keys keep working through the 'unlock'
-- action of the locks. A new combination needs nothing but an entry here.
-- Attention: the meat is no inventory item, it is eaten right away. For 'meat with Emma' it would need an own resource
-- (e.g. MeatItem) in the inventory xml and in INVENTORY_RESOURCE_NAMES.
CLICK2POINT_USE_ITEM =
{
    Emma =
    {
        FlowerItem = { speech = "For you, Emma. The freshest flower of the whole Stone Age.", consume = true },
        -- TODO (Content): further items for Emma. Pattern:
        -- <My>Item = { speech = "<What Lax says>", consume = false },
    },
    -- The pyramid (PYRAMID_PUZZLES): the blue crystal on the podest, the coin into the socket. What Lax says comes from PYRAMID_PUZZLES.lines.
    CrystalPodest =
    {
        CrystalOrbItem = { action = "placeCrystal", consume = true },
    },
    DiskSocket =
    {
        GearItem = { action = "placeDisk", consume = true },
    },
    -- The sheet music onto the piano (Level27), see PIANO.sheetFlag. What Lax says comes from PIANO.sheetPlacedLines.
    Piano =
    {
        SheetMusicItem = { action = "placeSheetMusic", consume = true },
    },
    -- Flowers for Agathe (Level36, AGATHE_LEVEL36): unlocks her second riddle. Not consumed here, giveAgatheFlowers takes them only in Level36.
    Agathe =
    {
        FlowerItem = { action = "giveAgatheFlowers", consume = false },
    },
    -- TODO (Content): items used on other targets (TagName of the target). An action needs a branch in performAction. Pattern:
    -- <MyTargetTagName> =
    -- {
    --     <My>Item = { action = "<myAction>", speech = "<What Lax says>", consume = true },
    -- },
};

-- Emma's shop in Level38 (PlayerShop.lua, ShopState in PrehistoricLax.lua). After her greeting (EmmaLevel38.lua) her shelf opens: the
-- MyGUIItemBoxComponent boxName of Emma (Level38.scene), one slot per item, the resource names are set in the scene. Clicking a slot (mouse,
-- touch or the pad focus) checks the item in this order: coming soon, bought already (once), ability missing (requiresFlag), pocket full
-- (maxCount), not enough coins. The first one that fails is told by Emma, Lax answers. Else she asks (askLine) and the
-- SpeechDecisionComponent of Emma shows "Buy it!" / "Rather not.". B, the inventory key or a verb button close the shop.
--   price:         coins, also put into the slot as 'Buy Value' (the tool tip shows it)
--   amount:        how many come with one purchase (the slot shows it)
--   maxCount:      at most this many in the inventory (getRememberedInventoryQuantity), a purchase must fit completely
--   once:          bought only once, world flag "Shop_<resource>" (part of the save game). Gone from the shelf for good after that.
--   hideWhenFull:  gone from the shelf while the player has maxCount of it, back when it is used up (PlayerShop.isOffShelf)
--   strength:      not an inventory item: the strength of the player goes up by this for good
--   requiresFlag:  a world flag (ability) the player needs, else requiresRefusal
--   comingSoon:    shown in the shelf, but not for sale yet (the sword: Lax makes the mesh)
--   replaces:      an item that leaves the inventory with the purchase (the empty bomb, see BOMB)
--   equipWeapon:   the weapon (WEAPONS) goes straight into the hand of the player
--   achievement:   buying it unlocks this achievement (id in ACHIEVEMENTS.list), e.g. the sword
--   askLine:       Emma's question before the answers come up. boughtLines / playerBought: after the purchase.
--   *Refusal:      { emma = "...", lax = "..." }: Emma says why not, Lax answers.
SHOP_EMMA =
{
    boxName = "Shop",
    -- How often bombs were bought (a global value, part of the save game): after saveHintAfterBombPurchases, without the sword, Emma's hint
    -- to save up for it (saveHint), once (saveHintFlag).
    bombPurchasesKey = "Shop_BombPurchases",
    saveHintFlag = "Shop_SaveHint",
    saveHintAfterBombPurchases = 3,
    swordResource = "SwordItem",

    welcomeLines = { "Have a look at my shelf. Just point at what you like." },
    declineLines = { "Looking is free. For now." },
    leaveLines = { "Come back when you are richer. Or smarter." },
    leaveAnswer = "I can manage one of the two.",
    decisionOptions = "Buy it!;Rather not.",
    noMoneyRefusals =
    {
        { emma = "You do not have enough coins for that. Shall I give you a stone to suck on instead?", lax = "Crap. I should not have thrown my coins into the well." },
        { emma = "There is no credit here. The stone tablet is already full with your name.", lax = "Crap. And I thought we were friends." }
    },
    saveHint = { emma = "Bombs again? You know you could also save up. For something sharp, for example.", lax = "Saving is for people without crocodiles." },

    items =
    {
        {
            resource = "EnergyTankItem", price = 500, amount = 1, maxCount = 1, hideWhenFull = true,
            askLine = "An energy tank, 500 coins. Drink it when you are almost done for, and you are fit again.",
            boughtLines = { "Here you go. Drink it when you see stars, not before." },
            playerBought = "Mmh, smells like strawberry and dinosaur.",
            fullRefusal = { emma = "Only one tank fits in your pocket. You are not a mammoth.", lax = "Not yet." }
        },
        {
            resource = "InvincibleStarItem", price = 200, amount = 1, maxCount = 3,
            askLine = "A lucky star, 200 coins. Use it, and for twenty seconds nothing can hurt you.",
            boughtLines = { "Twenty seconds unbeatable. After that you are the old Lax again." },
            playerBought = "Twenty seconds are enough for a hero.",
            fullRefusal = { emma = "Three lucky stars are enough luck for one boy.", lax = "You can never have too much luck. But fine." }
        },
        {
            resource = "StrengthItem", price = 500, once = true, strength = 10,
            askLine = "My stone dumbbell, 500 coins. Train with it once and you are stronger for good.",
            boughtLines = { "Lift it twenty times. Good, that is enough. You are stronger now." },
            playerBought = "I can feel it! My arms are made of stone!",
            ownedRefusal = { emma = "You already trained with it. Any more muscles and you will not fit through my door.", lax = "Fair enough." }
        },
        {
            resource = "HelmetLampItem", price = 500, amount = 1, once = true,
            askLine = "A helmet with a lamp, 500 coins. You will need it in the dark caves.",
            boughtLines = { "With it you can see in the dark. And everybody can see you. That is the catch." },
            playerBought = "Finally I am a light in this world.",
            ownedRefusal = { emma = "You already have one. Do you want to wear two helmets on top of each other?", lax = "Would look stylish, though." }
        },
        {
            resource = "BombItem", price = 200, amount = 5, maxCount = 10, requiresFlag = ABILITY_CARRY, replaces = "BombEmptyItem",
            askLine = "Five bombs for 200 coins. And keep them away from the campfire!",
            boughtLines = { "Throw, run away, cover your ears. In that order.", "And do not stand next to it when it goes off. It hurts you too!" },
            playerBought = "Throw, cover my ears, run away. Got it.",
            requiresRefusal = { emma = "Learn to throw first, boy! Otherwise it blows up in your hand.", lax = "I can throw! I have just... never thrown anything." },
            fullRefusal = { emma = "You have more than enough bombs. Any more in your pocket and you are a bomb yourself.", lax = "True. I can already hear it ticking." }
        },
        {
            resource = "SwordItem", price = 4000, amount = 1, once = true, equipWeapon = "Sword", achievement = "Sword",
            askLine = "My best piece. 4000 coins. Please do not scare Agathe with it.",
            boughtLines = { "My best piece. Please do not scare Agathe with it.", "Hold your blow a while and let go: then it whirls around. But that costs you breath." },
            playerBought = "I am a knight now. In the stone age. That is very modern.",
            comingSoonRefusal = { emma = "The sword? My grandpa is still sharpening it. Come back later.", lax = "Tell him to hurry. The crocodiles are not waiting." },
            ownedRefusal = { emma = "You already have it. One sword is enough for one boy.", lax = "Two would be cooler, though." },
            noMoneyRefusal = { emma = "4000 coins, boy. You will have to punch out a few more crocodiles for that.", lax = "But they never carry a wallet!" }
        },
        {
            -- The heart: never into the inventory, energy = 20 energy at once (clamped to the max energy). As often as he likes,
            -- only not with full energy (fullRefusal).
            resource = "HeartItem", price = 200, amount = 1, energy = 20,
            askLine = "A fresh heart, 200 coins. Eat it, and you get 20 energy back at once.",
            boughtLines = { "There you go. Your cheeks are red again." },
            playerBought = "Mmh. Tastes like... a second chance.",
            fullRefusal = { emma = "You are bursting with health already. Come back when something has bitten you.", lax = "That will not take long around here." }
        }
    }
};

-- The energy tank (EnergyTankItem, bought in Emma's shop). 'Use' on the player: the energy is full again, the tank is gone.
ENERGY_TANK =
{
    resource = "EnergyTankItem",
    usedLines = { "Glug glug glug... Aaah! Like new!" },
    fullLines = { "I am still fit. I will keep it for later." }
};

-- The lucky star (InvincibleStarItem, bought in Emma's shop). 'Use' on the player: for 'seconds' (20) nothing hurts him, he blinks and the
-- level music plays 'musicPitch' times faster (getLevelMusic():setPitch). The star is gone.
LUCKY_STAR =
{
    resource = "InvincibleStarItem",
    seconds = 20.0,
    blinkInterval = 0.06,
    musicPitch = 1.5,
    -- The golden capsule around him while the star shines (LuckyStarShield in global.scene: ProceduralGeometry Capsule, datablock
    -- LuckyStarShield). It follows him every frame at shieldOffset over his feet and breathes with shieldPulse (scale) at shieldPulseSpeed.
    -- In the last shieldWarnTime seconds it flickers every shieldWarnInterval, the star is about to go out.
    shieldName = "LuckyStarShield",
    shieldOffset = Vector3(0, 0.95, 0),
    shieldPulse = 0.05,
    shieldPulseSpeed = 6.0,
    shieldWarnTime = 3.0,
    shieldWarnInterval = 0.15,
    usedLines = { "Nothing can stop me now!" },
    activeLines = { "I am still shining. One star at a time." }
};

-- The helmet with the lamp (HelmetLampItem, bought in Emma's shop). 'Use' on the player puts it on or takes it off. It stays on through
-- every door (Session.helmetLampOn), until he takes it off. For the dark caves.
--   wornName:      the helmet in global.scene (HelmetLamp.mesh), on the head bone by the TagPointComponent HelmetLampOnHead of the player
--   lightName:     the spot light in global.scene (LightSpotComponent, PowerScale 0 there, so it is dark in the editor). It follows the head
--                  every frame (updateHelmetLamp) and shines where he looks, a bit down.
--   lampHeight:    height of the lamp on his head above the feet (lampOffset on top). lightRadius: the light starts this far from it, on the
--                  side it shines to. pitchDegrees: down.
--   power:         PowerScale of the light while the helmet is on
HELMET_LAMP =
{
    resource = "HelmetLampItem",
    wornName = "HelmetLampWorn",
    lightName = "HelmetLampLight",
    -- The light starts on a circle of lightRadius around the lamp on the head (lampHeight above the feet, plus lampOffset),
    -- on the side it shines to, so it never starts inside his head. Formerly lightHeight 1.1 / lightForward 0.3.
    lampHeight = 1.45,
    lampOffset = Vector3(0, 0, 0),
    lightRadius = 0.45,
    -- 15 showed the floor, but not where he falls to when he goes down a level. Down by pitchDegrees, falling by
    -- fallPitchDegrees (PrehistoricLax.lua updateHelmetLamp, it glides between them).
    pitchDegrees = 30.0,
    fallPitchDegrees = 60.0,
    power = 20.0,
    onLines = { "Let there be light!" },
    offLines = { "Lights out. The glow worms in the lamp need a break." }
};

-- The bombs (BombItem, bought in Emma's shop, only with ABILITY_CARRY), see PlayerBomb.lua. 'Use' puts a bomb into the hand, it is carried
-- and thrown like a crate (CARRY). Only the throw costs a bomb: the fuse burns fuseSeconds, then it goes off. 'Use' again, a hit, a portal ...
-- put it back into the pocket. One bomb at a time.
--   objectName:     the one bomb of the game in global.scene (PhysicsActiveComponent, PhysicsExplosionComponent, particles, sound)
--   emptyResource:  the grey bomb, shown in the inventory when the last bomb was thrown (an item with 0 can not be shown)
--   gravity:        while it is in the hand and flies (hidden it has none). The throw arc is computed from it.
--   handOffsetX / handHeight: where it appears before it is hung on the hand
--   radius:         blast radius (m), enemies and the player within it are hit (x / y distance)
--   damageFactor:   enemies get Strength * CUDGEL_DAMAGE_FACTOR * damageFactor (WeaponStick.lua), knockbackFactor likewise
--   playerDamageShare: the player gets this share of it (half), with this knockback
--   shake:          camera shake (addShake), 0.7 = explosion
--   blastTime:      seconds after the blast until the next bomb can be taken (the particles play at the bomb)
BOMB =
{
    resource = "BombItem",
    emptyResource = "BombEmptyItem",
    objectName = "Bomb",
    gravity = Vector3(0, -29.9, 0),
    handOffsetX = 0.4,
    handHeight = 1.0,
    -- In the hand: offset in the local space of the hand bone (like CARRY.offsetPosition, which is made for the crates). With
    -- the crate offset it hung in the air. Estimated from the crate offset (bomb radius 0.22, origin in the middle). Tip: place the bomb in
    -- the hand in the editor, 'Bake Offset' of the TagPointComponent CarryInHand and copy the values here.
    carryOffsetPosition = Vector3(0.1, 0.0, -0.2),
    carryOffsetOrientation = Vector3(0, 0, 0),
    fuseSeconds = 2.0,
    radius = 3.0,
    damageFactor = 3.0,
    knockbackFactor = 2.0,
    playerDamageShare = 0.5,
    playerKnockbackHorizontal = 8.0,
    playerKnockbackUp = 8.0,
    playerKnockbackTime = 0.4,
    shake = 0.7,
    blastTime = 1.5,
    fuseParticleName = "BombFuse",
    blastParticleName = "BombBlast",
    smokeParticleName = "BombSmoke",
    soundName = "BombBlast",
    takeLines = { "Careful, careful... Throw it, do not cuddle it." },
    stowLines = { "Better back into the pocket." },
    busyLines = { "One bomb at a time. I only have two ears to cover." },
    emptyLines = { "No bombs left. Emma has new ones." }
};

-- The weapons of the player (Club, Sword, later more swords or the whip). Exactly one is in his hand: getEquippedWeaponName, a global value
-- (WEAPONS.equippedKey, part of the save game). 'Use' with the item of a weapon (CLICK2POINT_USE_ON_SELF, weapon = ...) takes it into the
-- hand, 'Use' with the item of the weapon that is in the hand puts it away, the club comes back. Buying the sword takes it into the hand at once.
-- Every weapon is a global game object in global.scene that hangs at the right hand (its own TagPointComponent of the player, so every
-- weapon has its own grip offset). The ones not in the hand are hidden (PlayerWeapons.lua) and do no damage.
-- All damage is done by WeaponStick.lua (it runs on the club). Another weapon only forwards its kinematic contact with its name
-- (WeaponSword.lua -> onWeaponKinematicContact). A NEW SWORD: copy the game object WeaponSword (other mesh, the node scale is the reach,
-- a new Id), copy WeaponSword.lua with the new name, a TagPointComponent for it on the player, an entry here and an item.
--   objectName:     the weapon game object in global.scene
--   resources:      the inventory items that take it into the hand
--   requiresAny:    it is only taken into the hand while one of these items is in the inventory (else the club, e.g. an old save game)
--   damageFactor / knockbackFactor: times the cudgel damage (Strength * CUDGEL_DAMAGE_FACTOR) and the knockback of a blow
--   strongCudgel:   the strong cudgel of Level35 (ABILITY_STRONG_CUDGEL) makes this one bigger (STRONG_CUDGEL.scale)
--   deflect:        a blow sends projectiles back (EnemyProfiles with isProjectile: eggs, rocks, stones, spears): within 'reach' in front of
--                   him and 'height' above his feet, while the damage window of the swing is open. They fly back with 'speed' and 'up'
--                   and do not hurt him any more.
--   spin:           the charged spin (like the special of Final Fight): hold the action key 'chargeTime' seconds (the blow comes first as
--                   always, Lax sparkles when it is charged), let go: Lax spins 'turns' times in 'duration' seconds on the spot, nothing can hit
--                   him meanwhile, every enemy within 'radius' is hit (damageFactor / knockbackFactor on top of the weapon's), projectiles
--                   around him are sent back. It costs 'energyCost' energy; with not more than that left there is no spin (tiredLines).
--                   overlaySpeed: speed of the punch overlay meanwhile (the arm goes out).
WEAPONS =
{
    equippedKey = "EquippedWeapon",
    defaultName = "Club",
    list =
    {
        Club =
        {
            objectName = "WeaponStick",
            resources = { "ClubItem", "ClubStrongItem" },
            damageFactor = 1.0,
            knockbackFactor = 1.0,
            strongCudgel = true,
            equipLines = { "Back to my good old club." }
        },
        Sword =
        {
            objectName = "WeaponSword",
            resources = { "SwordItem" },
            requiresAny = { "SwordItem" },
            damageFactor = 1.5,
            knockbackFactor = 1.2,
            deflect = { reach = 1.8, height = 2.2, speed = 10.0, up = 3.0 },
            spin =
            {
                chargeTime = 0.8,
                energyCost = 10,
                duration = 0.5,
                turns = 1,
                radius = 2.2,
                damageFactor = 2.0,
                knockbackFactor = 2.0,
                overlaySpeed = 1.6
            },
            equipLines = { "The sword! Now I am a knight. In the stone age." }
        }
    },
    alreadyLines = { "I am holding it already." },
    tiredLines = { "Too weak for a spin. I would only fall over." }
};

function getEquippedWeaponName()
    local value = AppStateManager:getGameProgressModule():getGlobalValue(WEAPONS.equippedKey);
    if (nil == value) then
        return WEAPONS.defaultName;
    end
    local name = value:getValueString();
    if (nil == name or nil == WEAPONS.list[name]) then
        return WEAPONS.defaultName;
    end
    return name;
end

function setEquippedWeaponName(name)
    AppStateManager:getGameProgressModule():setGlobalStringValue(WEAPONS.equippedKey, name);
end

-- 'Use' with an item that was picked in the inventory, but on the player himself (no target needed), e.g. the diving goggles.
--   key:   the resource name of the item as in InventoryItemsPrehistoricLax.xml
--   action = "..."   see performAction in PrehistoricLax.lua
-- A target in front of the player with an own entry for this item in CLICK2POINT_USE_ITEM wins. The item stays in the inventory.
CLICK2POINT_USE_ON_SELF =
{
    DivingGogglesItem = { action = "toggleDivingGoggles" },
    -- Bought in Emma's shop (SHOP_EMMA), used up: see ENERGY_TANK and LUCKY_STAR.
    EnergyTankItem = { action = "useEnergyTank" },
    InvincibleStarItem = { action = "useLuckyStar" },
    -- On and off, see HELMET_LAMP.
    HelmetLampItem = { action = "toggleHelmetLamp" },
    -- A bomb into the hand, see BOMB. The empty one only says that there are no bombs left.
    BombItem = { action = "useBomb" },
    BombEmptyItem = { action = "useBomb" },
    -- Into the hand or away again, see WEAPONS.
    ClubItem = { action = "equipWeapon", weapon = "Club" },
    ClubStrongItem = { action = "equipWeapon", weapon = "Club" },
    SwordItem = { action = "equipWeapon", weapon = "Sword" },
};

-- Picks a random entry out of a list of sentences.
function randomLine(lines)
    return lines[math.random(1, #lines)];
end

-- Long sentences need to stay up longer. Saves a duration per line.
function speechDurationFor(text)
    local duration = CLICK2POINT.speechBaseTime + string.len(text) * CLICK2POINT.speechTimePerCharacter;
    if (duration > CLICK2POINT.speechMaxTime) then
        duration = CLICK2POINT.speechMaxTime;
    end
    return duration;
end
