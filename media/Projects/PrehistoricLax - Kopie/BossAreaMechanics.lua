module("BossAreaMechanics", package.seeall);
-- Scene: Level5, Level11

require("init");

local bossAreaMechanics = nil

BossAreaMechanics = {}

BossAreaMechanics["connect"] = function(gameObject)
    bossAreaMechanics = AppStateManager:getGameObjectController():castGameObject(gameObject);
    local physicsTriggerComponent = bossAreaMechanics:getPhysicsTriggerComponent();

    -- The boss of this arena is already defeated (a later visit, or a loaded save game): every door that waits for it opens, e.g. the
    -- gate in front of the pedestal in Level11. Only doors with a living joint move (JointActivate true in the scene), a door
    -- without one ignores the target (the entrance gate is opened by its lever, see applyPulledLevers).
    if (false == isBossAliveInScene()) then
        local defeatedAreaDoors = AppStateManager:getGameObjectController():getGameObjectsFromCategory("BossAreaDoor");
        for key, areaDoor in pairs(defeatedAreaDoors) do
            local areaDoorGameObject = AppStateManager:getGameObjectController():castGameObject(areaDoor);
            areaDoorGameObject:getJointSliderActuatorComponent():setLinearRate(10);
            areaDoorGameObject:getJointSliderActuatorComponent():setTargetPosition(5);
        end
    end
    
    physicsTriggerComponent:reactOnEnter(function(visitorGameObject)
        visitorGameObject = AppStateManager:getGameObjectController():castGameObject(visitorGameObject);

        -- No undefeated boss in this scene (it is not there anymore, see applyWorldState): the doors stay open,
        -- otherwise the player would be locked in an empty arena. Which enemy is a boss comes from its profile
        -- (isBoss in EnemyProfiles), so this script works for every boss area.
        if (false == isBossAliveInScene()) then
            do return end;
        end
          
        local areaDoors = AppStateManager:getGameObjectController():getGameObjectsFromCategory("BossAreaDoor");

        for key, areaDoor in pairs(areaDoors) do
            -- The table holds the raw pointer. Without the cast lua only sees part of the class, which
            -- is why getTagName() worked and getName() came back nil.
            local areaDoorGameObject = AppStateManager:getGameObjectController():castGameObject(areaDoor);
 
            -- Attention: NO setActivated(true) here, and no activateGameObjectComponentsFromReferenceId
            -- either. Activating the component releases the joint and creates a new one, and a slider
            -- actuator measures its position relative to the frame it was created in. A door standing
            -- open would therefore sit at position 0 again, a target of 0 would already be reached and
            -- nothing moves at all. The joint is alive since the door opened, so only the new target is
            -- pushed into it.
            --
            -- The rate is positive: the direction comes from the difference between the current position
            -- and the target, not from the sign of the rate (ndOgreSliderActuator::SetLinearRate applies
            -- ndAbs to it anyway).
            areaDoorGameObject:getJointSliderActuatorComponent():setLinearRate(10);
            areaDoorGameObject:getJointSliderActuatorComponent():setTargetPosition(0);
            
        end
		
		local eventData = {};
        AppStateManager:getScriptEventManager():queueEvent(EventType.BossFightStartEvent, eventData);
    end);
end