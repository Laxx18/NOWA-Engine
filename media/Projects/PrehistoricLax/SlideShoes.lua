module("SlideShoes", package.seeall);

require("init");

---------------------------------------------------------------------------------------------------
-- SlideShoes: with the slide shoes (ABILITY_CAN_SLIDE, item ShoesSlide from the wheel riddle of Level40) Lax slides down a slope while
-- ducking (PlayerControllerJumpNRunComponent, canSlide, see applyAbilities in init.lua). Fast enough he mows enemies down: they die at
-- once (all energy gone) and fly away as a ragdoll, like an enemy hit by the rolling stone (MainGameObject.lua onDangerEnemyContact).
-- Values in SLIDE_SHOES in init.lua. Bosses are not mowed down (isBossTagName), and neither are projectiles (profile isProjectile).
--
-- Required by PrehistoricLax.lua: setup in connect, reset in disconnect, update every frame (initSlideShoes / resetSlideShoes /
-- updateSlideShoes there).
---------------------------------------------------------------------------------------------------

local player = nil;
local playerController = nil;
local animationBlender = nil;

-- Ids of the enemies of the scene, refreshed every SLIDE_SHOES.enemyRefreshTime seconds.
local enemyIds = {};
local refreshTimer = 0;
-- Enemies that are dead already (by the shoes or by anything else, EnemyDeadEvent): a corpse must not die twice.
local deadIds = {};
local enemyDeadListenerId = nil;

local function onEnemyDead(eventData)
    local enemyId = eventData["enemyId"];
    if (nil ~= enemyId) then
        deadIds[enemyId] = true;
    end
end

function setup()
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    playerController = nil;
    animationBlender = nil;
    if (nil ~= player) then
        playerController = player:getPlayerControllerJumpNRunComponent();
        if (nil ~= playerController) then
            animationBlender = playerController:getAnimationBlender();
        end
    end
    enemyIds = {};
    deadIds = {};
    refreshTimer = 0;
    if (nil == enemyDeadListenerId) then
        enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, onEnemyDead);
    end
end

function reset()
    if (nil ~= enemyDeadListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
        enemyDeadListenerId = nil;
    end
    player = nil;
    playerController = nil;
    animationBlender = nil;
    enemyIds = {};
    deadIds = {};
end

local function refreshEnemies()
    enemyIds = {};
    local enemies = AppStateManager:getGameObjectController():getGameObjectsFromCategory("Enemy");
    -- Attention: the table from C++ starts at index 0, pairs() does not care.
    for key, object in pairs(enemies) do
        local enemy = AppStateManager:getGameObjectController():castGameObject(object);
        local tagName = enemy:getTagName();
        local profile = getEnemyProfile(tagName);
        if (nil ~= profile and true ~= profile.isProjectile and false == isBossTagName(tagName)) then
            enemyIds[#enemyIds + 1] = enemy:getId();
        end
    end
end

local function mowDown(enemy, directionX)
    local enemyId = enemy:getId();
    -- Right away, not only when the event arrives: the next frames must not kill it again.
    deadIds[enemyId] = true;

    -- BehaviorType.NONE, not STOP, see WeaponStick.lua.
    local pathFollowComponent = enemy:getAiPathFollowComponent();
    if (nil ~= pathFollowComponent) then
        local movingBehavior = pathFollowComponent:getMovingBehavior();
        if (nil ~= movingBehavior) then
            movingBehavior:setBehavior(BehaviorType.NONE);
        end
    end

    log("[SlideShoes] " .. enemy:getName() .. " mowed down");

    local eventData = {};
    eventData["enemyId"] = enemyId;
    eventData["enemyTagName"] = enemy:getTagName();
    eventData["hitDirection"] = Vector3(directionX, 0, 0);
    eventData["knockbackFactor"] = SLIDE_SHOES.knockbackFactor;
    AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyDeadEvent, eventData);
end

-- true while Lax slides: the slide ability, ducked and fast enough.
local function isSliding(velocity)
    if (nil == playerController or nil == animationBlender) then
        return false;
    end
    if (false == playerController:getCanSlide()) then
        return false;
    end
    if (false == animationBlender:isAnimationActive(AnimationBlender.ANIM_DUCK)) then
        return false;
    end
    return math.abs(velocity.x) >= SLIDE_SHOES.minSpeed;
end

function update(dt)
    if (nil == player or nil == SLIDE_SHOES) then
        do return end;
    end

    refreshTimer = refreshTimer - dt;
    if (refreshTimer <= 0) then
        refreshTimer = SLIDE_SHOES.enemyRefreshTime;
        refreshEnemies();
    end

    local velocity = playerController:getPhysicsComponent():getVelocity();
    if (false == isSliding(velocity)) then
        do return end;
    end

    local directionX = 1;
    if (velocity.x < 0) then
        directionX = -1;
    end
    local playerPosition = player:getPosition();
    local controller = AppStateManager:getGameObjectController();
    for i = 1, #enemyIds do
        local enemyId = enemyIds[i];
        if (true ~= deadIds[enemyId]) then
            local enemy = controller:getGameObjectFromId(enemyId);
            if (nil ~= enemy) then
                local delta = enemy:getPosition() - playerPosition;
                -- In front of him (or already overlapping a bit) and on his height.
                local ahead = delta.x * directionX;
                if (ahead >= -SLIDE_SHOES.behindReach and ahead <= SLIDE_SHOES.frontReach and math.abs(delta.y) <= SLIDE_SHOES.verticalReach
                    and math.abs(delta.z) <= SLIDE_SHOES.depthReach) then
                    mowDown(enemy, directionX);
                end
            end
        end
    end
end
