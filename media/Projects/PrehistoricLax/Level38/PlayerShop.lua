module("PlayerShop", package.seeall);

require("init");

---------------------------------------------------------------------------------------------------
-- Buying in a shop (Emma in Level38), see SHOP_EMMA in init.lua
--
-- PrehistoricLax.lua keeps the ShopState and thin forwarders (openShop, isShopSpeech, shopSpeechDone) and hands over what this module
-- needs in setup(). The shopkeeper script (Level38/EmmaLevel38.lua) opens the shop after its greeting (openShop) and hands every end of
-- a speech of the shopkeeper that the shop started to onSpeechDone.
--
-- The shopkeeper has:
--   MyGUIItemBoxComponent config.boxName:  the shelf, one slot per item (resource names set in the scene, 'Allow Drag Drop' off).
--                                          Price and amount come from the config (setBuyValue / setQuantity).
--   SpeechDecisionComponent:               "Buy it!" / "Rather not." (config.decisionOptions), Cancel Option 1, Suspend Pad Focus on.
--   SpeechBubbleComponent:                 Emma's lines. Lax answers in his own bubble.
--
-- While the shop is open the player stands still and the pad focus walks over the shelf (ShopState). B, the inventory key or a verb
-- button close it.
--
-- Attention: this module cannot see the file scope locals of PrehistoricLax.lua. They are handed over in setup().
---------------------------------------------------------------------------------------------------

-- Handed over by setup().
local player = nil;
local inventory = nil;
local inputDevice = nil;
-- function(): shows the attributes in the HUD again (updateHud of PrehistoricLax.lua).
local updateHud = nil;
-- function(name): takes the weapon into the hand (equipWeapon of an item, PlayerWeapons.lua).
local equipWeapon = nil;

local state =
{
    -- The shopkeeper and its components, nil while no shop runs.
    keeper = nil,
    config = nil,
    box = nil,
    decision = nil,
    bubble = nil,
    -- The shelf is up (ShopState).
    open = false,
    -- The bubble of the shopkeeper says lines of the shop: the shopkeeper script hands the end of it to onSpeechDone.
    ownsBubble = false,
    -- What comes after the line of the shopkeeper: { playerLine = "...", openDecision = true }
    afterSpeech = nil,
    -- The item the shopkeeper asked about, the answers are up.
    askedItem = nil,
    deciding = false,
    -- Closing: the back key (B) and the inventory key only count on a new press. The B that picked 'Rather not.' must not close the shop.
    backWasDown = true,
    inventoryKeyWasDown = true,
    exitRequested = false
};

local function shopLog(text)
    log("[PlayerShop] " .. text);
end

-- Lax says a line in his own bubble.
local function playerSays(text)
    if (nil == player or nil == text) then
        do return end;
    end
    local playerSpeechBubble = player:getSpeechBubbleComponent();
    playerSpeechBubble:setActivated(false);
    playerSpeechBubble:setCaptionCount(1);
    -- Attention: the captions of the component start at index 0.
    playerSpeechBubble:setCaptionAt(0, text);
    playerSpeechBubble:setSpeechDurationAt(0, speechDurationFor(text));
    playerSpeechBubble:restartSequence();
    playerSpeechBubble:setActivated(true);
end

-- The shopkeeper says the lines. afterSpeech: what comes when they are through (see onSpeechDone). keepCaption: the question stays up
-- while the answers are shown.
local function keeperSays(lines, afterSpeech, keepCaption)
    if (nil == state.bubble) then
        do return end;
    end
    -- Whatever Lax said last goes away, Emma has the word now.
    if (nil ~= player) then
        player:getSpeechBubbleComponent():setActivated(false);
    end
    state.bubble:setActivated(false);
    setNpcLines(state.bubble, lines);
    state.bubble:setKeepCaption(true == keepCaption);
    state.bubble:restartSequence();
    state.bubble:setActivated(true);
    state.ownsBubble = true;
    state.afterSpeech = afterSpeech;
end

-- Emma says why not, Lax answers.
local function refuse(refusal)
    keeperSays({ refusal.emma }, { playerLine = refusal.lax }, false);
end

local function findItem(resourceName)
    for i = 1, #state.config.items do
        if (state.config.items[i].resource == resourceName) then
            return state.config.items[i];
        end
    end
    return nil;
end

local function getOnceFlag(item)
    return "Shop_" .. item.resource;
end

local function getCoins()
    return getPlayerAttribute("Coins"):getValueNumber();
end

local function getGlobalNumber(key)
    local value = AppStateManager:getGameProgressModule():getGlobalValue(key);
    if (nil == value) then
        return 0;
    end
    return value:getValueNumber();
end

-- nil, if the item can be bought, else the refusal ({ emma, lax }).
local function getRefusal(item)
    if (true == item.comingSoon) then
        return item.comingSoonRefusal;
    end
    if (true == item.once and true == isWorldFlagSet(getOnceFlag(item))) then
        return item.ownedRefusal;
    end
    if (nil ~= item.requiresFlag and false == isWorldFlagSet(item.requiresFlag)) then
        return item.requiresRefusal;
    end
    if (nil ~= item.maxCount and getRememberedInventoryQuantity(item.resource) + (item.amount or 1) > item.maxCount) then
        return item.fullRefusal;
    end
    -- The heart: nothing to heal, the energy is full.
    if (nil ~= item.energy and getEnergy() >= getMaxEnergy(getLevel())) then
        return item.fullRefusal;
    end
    if (getCoins() < item.price) then
        return item.noMoneyRefusal or randomLine(state.config.noMoneyRefusals);
    end
    return nil;
end

-- true: the item is not on the shelf now (Lax 2026-12-01):
--   once:          bought once, gone from the shelf for good (sword, helmet lamp, dumbbell)
--   hideWhenFull:  gone while the player has maxCount of it, back when it is used up (the energy tank, one at a time)
local function isOffShelf(item)
    if (true == item.once and true == isWorldFlagSet(getOnceFlag(item))) then
        return true;
    end
    if (true == item.hideWhenFull and nil ~= item.maxCount and getRememberedInventoryQuantity(item.resource) >= item.maxCount) then
        return true;
    end
    return false;
end

-- Prices and amounts from the config into the shelf, so the scene can never show another price than the one that is paid. An item that is
-- off the shelf (isOffShelf) leaves its slot empty, one that comes back takes the first free slot. Called when the shop opens and after
-- every purchase.
local function fillShelf()
    for i = 1, #state.config.items do
        local item = state.config.items[i];
        local onShelf = state.box:getQuantity(item.resource);
        if (true == isOffShelf(item)) then
            if (onShelf > 0) then
                state.box:removeQuantity(item.resource, onShelf);
            end
        else
            if (0 == onShelf) then
                state.box:addQuantity(item.resource, item.amount or 1);
            end
            state.box:setBuyValue(item.resource, item.price);
            state.box:setQuantity(item.resource, item.amount or 1);
        end
    end
end

-- Pays and hands over the item. Called only after getRefusal said yes and the player picked "Buy it!".
local function buy(item)
    local coins = getPlayerAttribute("Coins");
    local newCoins = coins:getValueNumber() - item.price;
    coins:setValueNumber(newCoins);
    inventory:setQuantity("CoinItem", math.floor(newCoins));

    if (nil ~= item.strength) then
        local strength = getPlayerAttribute("Strength");
        strength:setValueNumber(strength:getValueNumber() + item.strength);
        -- Magic4.wav and the golden sparkles around Lax (init.lua)
        playPlayerMagic(true);
    elseif (nil ~= item.energy) then
        -- The heart: never into the inventory, the energy goes up at once (setEnergy clamps to the max energy).
        setEnergy(getEnergy() + item.energy);
    else
        local amount = item.amount or 1;
        -- E.g. the empty bomb: it leaves first, so the new bombs can take its slot.
        if (nil ~= item.replaces) then
            local replaced = getRememberedInventoryQuantity(item.replaces);
            if (replaced > 0) then
                inventory:removeQuantity(item.replaces, replaced);
                rememberInventoryItem(item.replaces, -replaced);
            end
        end
        inventory:addQuantity(item.resource, amount);
        -- Else the next scene would not bring it back, see restoreInventory in init.lua.
        rememberInventoryItem(item.resource, amount);
    end

    if (true == item.once) then
        setWorldFlag(getOnceFlag(item));
    end

    -- The sword goes straight into the hand.
    if (nil ~= item.equipWeapon and nil ~= equipWeapon) then
        equipWeapon(item.equipWeapon);
    end

    -- E.g. "Pricey, but sharp" for the sword, see ACHIEVEMENTS in init.lua. Lax says it after the lines of the shop.
    if (nil ~= item.achievement) then
        unlockAchievement(item.achievement);
    end

    if (nil ~= updateHud) then
        updateHud();
    end

    -- E.g. the sword leaves the shelf for good, see isOffShelf.
    fillShelf();

    shopLog("Bought " .. item.resource .. " for " .. tostring(item.price) .. " coins, coins left: " .. tostring(newCoins));

    -- Ka-ching: the SimpleSoundComponent "Cash" of the shopkeeper (Cash.wav, one-shot).
    local cash = state.keeper:getSimpleSoundComponentFromName("Cash");
    if (nil ~= cash) then
        cash:setActivated(false);
        cash:setActivated(true);
    end

    -- Bombs again and again, but no sword: once Emma tells him to save up.
    local c = state.config;
    if ("BombItem" == item.resource and nil ~= c.bombPurchasesKey) then
        local purchases = getGlobalNumber(c.bombPurchasesKey) + 1;
        AppStateManager:getGameProgressModule():setGlobalNumberValue(c.bombPurchasesKey, purchases);
        if (purchases >= c.saveHintAfterBombPurchases and false == isWorldFlagSet(c.saveHintFlag)
            and false == isWorldFlagSet("Shop_" .. c.swordResource)) then
            setWorldFlag(c.saveHintFlag);
            keeperSays({ c.saveHint.emma }, { playerLine = c.saveHint.lax }, false);
            do return end;
        end
    end

    keeperSays(item.boughtLines, { playerLine = item.playerBought }, false);
end

-- The answer of the player (SpeechDecisionComponent of the shopkeeper).
local function onDecision(index, option)
    shopLog("Answer " .. tostring(index) .. " (" .. tostring(option) .. ") for " .. tostring(nil ~= state.askedItem and state.askedItem.resource or "nothing"));
    state.deciding = false;
    local item = state.askedItem;
    state.askedItem = nil;
    if (nil ~= state.bubble) then
        state.bubble:setKeepCaption(false);
        state.bubble:setActivated(false);
    end
    state.ownsBubble = false;
    -- The B that picked 'Rather not.' is still down: no close on it.
    state.backWasDown = true;

    if (nil == item or false == state.open) then
        do return end;
    end

    if (0 == index) then
        -- Checked again: the coins can not have changed meanwhile, but this way nothing is ever sold for free.
        local refusal = getRefusal(item);
        if (nil ~= refusal) then
            refuse(refusal);
            do return end;
        end
        buy(item);
    else
        keeperSays(state.config.declineLines, nil, false);
    end
end

-- A slot of the shelf was clicked (mouse, touch or the pad focus).
local function onItemClicked(resourceName)
    shopLog("Clicked '" .. tostring(resourceName) .. "', open: " .. tostring(state.open) .. ", deciding: " .. tostring(state.deciding));
    if (false == state.open or true == state.deciding or nil == resourceName or "" == resourceName) then
        do return end;
    end

    local item = findItem(resourceName);
    if (nil == item) then
        shopLog("Item '" .. resourceName .. "' of the shelf is missing in the config.");
        do return end;
    end

    local refusal = getRefusal(item);
    if (nil ~= refusal) then
        refuse(refusal);
        do return end;
    end

    state.askedItem = item;
    -- The answers come at once with her question (Lax 2026-12-02: after the whole line plus voice they came much too late). Her question
    -- stays up (Keep Caption) while the answers are shown, see onSpeechDone (keepWhileDeciding).
    keeperSays({ item.askLine }, { keepWhileDeciding = true }, true);
    state.deciding = true;
    state.decision:open();
    shopLog("Asked for " .. item.resource .. ", answers opened, decision activated: " .. tostring(state.decision:isActivated()));
end


---------------------------------------------------------------------------------------------------
-- Called by PrehistoricLax.lua
---------------------------------------------------------------------------------------------------

function setup(values)
    player = values.player;
    inventory = values.inventory;
    inputDevice = values.inputDevice;
    updateHud = values.updateHud;
    equipWeapon = values.equipWeapon;
end

-- Remembers the shopkeeper. Returns false, if it has no shelf or no answers.
function prepare(keeper, config)
    local box = keeper:getMyGUIItemBoxComponentFromName(config.boxName);
    local decision = keeper:getSpeechDecisionComponent();
    if (nil == box or nil == decision) then
        shopLog(keeper:getName() .. " needs a MyGUIItemBoxComponent '" .. config.boxName .. "' and a SpeechDecisionComponent.");
        return false;
    end

    state.keeper = keeper;
    state.config = config;
    state.box = box;
    state.decision = decision;
    state.bubble = keeper:getSpeechBubbleComponent();
    return true;
end

-- ShopState enter
function enter()
    if (nil == state.keeper) then
        state.exitRequested = true;
        do return end;
    end

    state.open = true;
    state.deciding = false;
    state.askedItem = nil;
    state.exitRequested = false;
    -- The key that confirmed the last line may still be down.
    state.backWasDown = true;
    state.inventoryKeyWasDown = true;

    fillShelf();
    state.decision:setOptions(state.config.decisionOptions);
    state.decision:setCancelOption(1);
    state.decision:reactOnDecision(function(index, option)
        onDecision(index, option);
    end);
    state.box:reactOnMouseButtonClick(function(resourceName, gameObjectId, buttonId)
        onItemClicked(resourceName);
    end);
    state.box:setActivated(true);

    keeperSays(state.config.welcomeLines, nil, false);
    shopLog("Shop of " .. state.keeper:getName() .. " open, coins: " .. tostring(getCoins()));
end

-- ShopState execute
function execute(dt)
    if (false == state.open) then
        state.exitRequested = true;
        do return end;
    end

    local backDown = inputDevice:isActionDown(NOWA_A_ACTION);
    local inventoryKeyDown = inputDevice:isActionDown(NOWA_A_INVENTORY);

    -- While the answers are up, B is their 'Rather not.' (Cancel Option), not the end of the shop.
    if (true == state.deciding or (nil ~= state.decision and true == state.decision:isActivated())) then
        state.backWasDown = true;
        state.inventoryKeyWasDown = inventoryKeyDown;
        do return end;
    end

    if ((true == backDown and false == state.backWasDown) or (true == inventoryKeyDown and false == state.inventoryKeyWasDown)) then
        state.exitRequested = true;
    end
    state.backWasDown = backDown;
    state.inventoryKeyWasDown = inventoryKeyDown;
end

function wantsExit()
    return true == state.exitRequested;
end

-- A verb button was clicked while the shop is open: that ends it.
function requestExit()
    state.exitRequested = true;
end

-- ShopState exit. Emma says goodbye, Lax answers (the end of her line still comes through onSpeechDone).
function exit()
    if (false == state.open) then
        do return end;
    end
    state.open = false;
    state.exitRequested = false;
    state.askedItem = nil;

    if (nil ~= state.decision and true == state.decision:isActivated()) then
        state.decision:close();
    end
    state.deciding = false;
    if (nil ~= state.box) then
        state.box:setActivated(false);
    end

    if (nil ~= state.keeper and nil ~= state.bubble) then
        keeperSays(state.config.leaveLines, { playerLine = state.config.leaveAnswer }, false);
    end
    shopLog("Shop closed, coins: " .. tostring(getCoins()));
end

function isOpen()
    return true == state.open;
end

-- True, while the bubble of the shopkeeper says lines of the shop (also the goodbye after the shop closed).
function ownsBubble()
    return true == state.ownsBubble;
end

-- The shopkeeper is through with a line of the shop (its reactOnSpeechDone, see EmmaLevel38.lua).
function onSpeechDone()
    local afterSpeech = state.afterSpeech;
    state.afterSpeech = nil;

    -- Her question is through while the answers are still up: it stays (Keep Caption), onDecision takes it away.
    if (nil ~= afterSpeech and true == afterSpeech.keepWhileDeciding and true == state.deciding) then
        do return end;
    end

    -- The question stays up (Keep Caption), the answers come.
    if (nil ~= afterSpeech and true == afterSpeech.openDecision) then
        if (true == state.open and nil ~= state.askedItem) then
            state.deciding = true;
            state.decision:open();
            shopLog("Answers for " .. state.askedItem.resource .. " opened, decision activated: " .. tostring(state.decision:isActivated()));
            do return end;
        end
        shopLog("Answers NOT opened, open: " .. tostring(state.open) .. ", asked item: " .. tostring(nil ~= state.askedItem));
        state.bubble:setKeepCaption(false);
    end

    if (nil ~= state.bubble) then
        state.bubble:setActivated(false);
    end
    state.ownsBubble = false;

    if (nil ~= afterSpeech and nil ~= afterSpeech.playerLine) then
        playerSays(afterSpeech.playerLine);
    end
end

-- Called in disconnect of PrehistoricLax.lua (scene change). The closures of the shopkeeper's components are cleared by the components.
function reset()
    if (nil ~= state.decision and true == state.decision:isActivated()) then
        state.decision:close();
    end
    if (nil ~= state.box) then
        state.box:setActivated(false);
    end
    if (nil ~= state.bubble) then
        state.bubble:setKeepCaption(false);
    end
    state.keeper = nil;
    state.config = nil;
    state.box = nil;
    state.decision = nil;
    state.bubble = nil;
    state.open = false;
    state.ownsBubble = false;
    state.afterSpeech = nil;
    state.askedItem = nil;
    state.deciding = false;
    state.exitRequested = false;
    player = nil;
    inventory = nil;
    inputDevice = nil;
    updateHud = nil;
end
