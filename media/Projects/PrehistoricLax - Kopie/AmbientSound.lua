module("AmbientSound", package.seeall);
-- Scene: Level30
--
-- A sound of the level from far away, now and then (the dinosaur call dino1.wav in the canyon of Level30). Put this script
-- (LuaScriptComponent, HasCommonScript true) on a game object with a SimpleSoundComponent (Loop false, Activated false,
-- FadeInFadeOut 0 0, RelativeToListener true, DistanceVolume false). It plays the sound after a random pause between
-- AMBIENT_SOUND.minPause and AMBIENT_SOUND.maxPause seconds, again and again. The first one comes after firstPause at the earliest.
-- Every game object with this script runs its own copy (common script, own module per game object).

require("init");

local ambient = {};

AmbientSound = {}

local function nextPause(minimum, maximum)
    return minimum + math.random() * (maximum - minimum);
end

AmbientSound["connect"] = function(gameObject)
    ambient = {};
    ambient.gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    ambient.sound = ambient.gameObject:getSimpleSoundComponent();
    if (nil == ambient.sound) then
        log("[AmbientSound] " .. ambient.gameObject:getName() .. " has no SimpleSoundComponent.");
        do return end;
    end
    ambient.sound:setActivated(false);
    ambient.timer = nextPause(AMBIENT_SOUND.firstPause, AMBIENT_SOUND.maxPause);
end

AmbientSound["disconnect"] = function()
    if (nil ~= ambient.sound) then
        ambient.sound:setActivated(false);
    end
    ambient = {};
end

AmbientSound["update"] = function(dt)
    if (nil == ambient.sound) then
        do return end;
    end
    ambient.timer = ambient.timer - dt;
    if (ambient.timer <= 0) then
        ambient.timer = nextPause(AMBIENT_SOUND.minPause, AMBIENT_SOUND.maxPause);
        ambient.sound:setActivated(false);
        ambient.sound:setActivated(true);
    end
end
