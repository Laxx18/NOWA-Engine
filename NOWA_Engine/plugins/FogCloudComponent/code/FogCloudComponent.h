/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef FOGCLOUDCOMPONENT_H
#define FOGCLOUDCOMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

namespace NOWA
{
    /**
     * @brief		Volumetric fog made of a point cloud: many soft, camera facing fog puffs, which fill a box in the level.
     *				Unlike a depth fog post effect, the fog is really there, in the corridors, between the walls and around the player,
     *				not only far away from the camera.
     *
     *				AREA
     *				The box 'Area Size' is centred on the position of this game object (e.g. a Node). For a 2.5D level: as wide and high as the level,
     *				and in Z from behind the play plane up to just behind the front faces of the blocks. Then every puff, which reaches into a block,
     *				is hidden exactly along the outline of the block and no hard cut line is visible.
     *
     *				SIMULATION (logic thread)
     *				'Puff Count' puffs are spread over the box (seed 'Seed'). They drift with 'Wind Velocity' and wrap around inside the box,
     *				near the borders of the box they fade out ('Edge Fade'), so the wrap is never visible. Every puff slowly wobbles ('Turbulence'),
     *				turns ('Rotation Speed') and breathes ('Breath Speed': size and opacity pulse a little).
     *				Bodies of 'Categories' with a PhysicsActiveComponent stir the fog: puffs are pushed away from them and dragged along with their
     *				velocity ('Stir Strength', 'Stir Radius') and float back afterwards.
     *
     *				RENDERING (render thread)
     *				One ManualObject in world space with a constant vertex count (6 per puff). The quads are turned to the camera on the render thread
     *				(no lag), sorted from back to front and blended with an unlit, alpha blended datablock (depth check on, depth write off).
     *				'Fog Color' is an HDR colour (values above 1 for HDR scenes), 'Shading' makes the lower part of each puff darker, so the puffs look round.
     *				Puffs close to the camera fade out ('Near Fade Distance'), so the camera never flies through a puff.
     */
    class EXPORTED FogCloudComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<FogCloudComponent> FogCloudComponentPtr;

        /// Upper limit for 'Puff Count'. Part of the constant vertex count (6 vertices per puff).
        static const int MAX_PUFFS = 4000;

    public:
        FogCloudComponent();

        virtual ~FogCloudComponent();

        /**
         * @see		Ogre::Plugin::install
         */
        virtual void install(const Ogre::NameValuePairList* options) override;

        /**
         * @see		Ogre::Plugin::initialise
         */
        virtual void initialise() override;

        /**
         * @see		Ogre::Plugin::shutdown
         */
        virtual void shutdown() override;

        /**
         * @see		Ogre::Plugin::uninstall
         */
        virtual void uninstall() override;

        /**
         * @see		Ogre::Plugin::getName
         */
        virtual const Ogre::String& getName() const override;

        /**
         * @see		Ogre::Plugin::getAbiCookie
         */
        virtual void getAbiCookie(Ogre::AbiCookie& outAbiCookie) override;

        /**
         * @see		GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see		GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         * @see		GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see		GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see		GameObjectComponent::onCloned
         */
        virtual bool onCloned(void) override;

        /**
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void);

        /**
         * @see		GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        /**
         * @see		GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        /**
         * @see		GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see		GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see		GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        /**
         * @see		GameObjectComponent::isActivated
         */
        virtual bool isActivated(void) const override;

        /**
         * @brief		Sets the size of the fog box in meters. The box is centred on the position of this game object.
         */
        void setAreaSize(const Ogre::Vector3& areaSize);

        Ogre::Vector3 getAreaSize(void) const;

        /**
         * @brief		Sets the number of fog puffs in the box (1 - 4000). Changing it rebuilds the fog.
         */
        void setPuffCount(int puffCount);

        int getPuffCount(void) const;

        void setPuffSizeMin(Ogre::Real puffSizeMin);

        Ogre::Real getPuffSizeMin(void) const;

        void setPuffSizeMax(Ogre::Real puffSizeMax);

        Ogre::Real getPuffSizeMax(void) const;

        /**
         * @brief		Sets the colour of the fog. HDR: values above 1 are fine and needed in HDR scenes with a bright sun.
         */
        void setFogColor(const Ogre::Vector3& fogColor);

        Ogre::Vector3 getFogColor(void) const;

        /**
         * @brief		Sets the opacity of a single puff (0 - 1). Many puffs over each other make the fog thicker.
         */
        void setDensity(Ogre::Real density);

        Ogre::Real getDensity(void) const;

        /**
         * @brief		Fades the density to the given value within the given seconds, e.g. to let the fog lift after a puzzle.
         */
        void fadeDensity(Ogre::Real targetDensity, Ogre::Real seconds);

        void setShading(Ogre::Real shading);

        Ogre::Real getShading(void) const;

        void setHeightFade(Ogre::Real heightFade);

        Ogre::Real getHeightFade(void) const;

        void setEdgeFade(Ogre::Real edgeFade);

        Ogre::Real getEdgeFade(void) const;

        void setNearFadeDistance(Ogre::Real nearFadeDistance);

        Ogre::Real getNearFadeDistance(void) const;

        void setWindVelocity(const Ogre::Vector3& windVelocity);

        Ogre::Vector3 getWindVelocity(void) const;

        void setTurbulence(Ogre::Real turbulence);

        Ogre::Real getTurbulence(void) const;

        void setBreathSpeed(Ogre::Real breathSpeed);

        Ogre::Real getBreathSpeed(void) const;

        void setRotationSpeed(Ogre::Real rotationSpeed);

        Ogre::Real getRotationSpeed(void) const;

        void setCategories(const Ogre::String& categories);

        Ogre::String getCategories(void) const;

        void setStirStrength(Ogre::Real stirStrength);

        Ogre::Real getStirStrength(void) const;

        void setStirRadius(Ogre::Real stirRadius);

        Ogre::Real getStirRadius(void) const;

        /**
         * @brief		Sets the seed of the random puff distribution. Changing it rebuilds the fog.
         */
        void setSeed(int seed);

        int getSeed(void) const;

        /**
         * @brief		Sets the texture of a puff (white with a soft alpha, e.g. FogCloudPuff.png). Changing it rebuilds the fog.
         */
        void setTextureName(const Ogre::String& textureName);

        Ogre::String getTextureName(void) const;

        /**
         * @brief		Pushes the puffs around the given world position away, e.g. for an explosion, a gust or a stomp.
         */
        void stir(const Ogre::Vector3& position, Ogre::Real radius, Ogre::Real strength);

    public:
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("FogCloudComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "FogCloudComponent";
        }

        static bool canStaticAddComponent(GameObject* gameObject);

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Volumetric fog as a point cloud: many soft, camera facing fog puffs fill the box 'Area Size' around this game object (e.g. a Node). "
                   "They drift with the wind, wobble, turn and breathe, fade out at the borders of the box and close to the camera, and bodies of 'Categories' "
                   "stir them when they walk through. For a 2.5D level: put the box behind the front faces of the blocks, then the puffs are hidden exactly along "
                   "the outline of the blocks. 'Fog Color' is HDR (values above 1 for bright HDR scenes). The puff texture is 'Texture' (default FogCloudPuff.png). "
                   "Lua: setDensity(density), fadeDensity(target, seconds), stir(position, radius, strength). Only visible while the simulation runs.";
        }

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrAreaSize(void)
        {
            return "Area Size";
        }
        static const Ogre::String AttrPuffCount(void)
        {
            return "Puff Count";
        }
        static const Ogre::String AttrPuffSizeMin(void)
        {
            return "Puff Size Min";
        }
        static const Ogre::String AttrPuffSizeMax(void)
        {
            return "Puff Size Max";
        }
        static const Ogre::String AttrFogColor(void)
        {
            return "Fog Color";
        }
        static const Ogre::String AttrDensity(void)
        {
            return "Density";
        }
        static const Ogre::String AttrShading(void)
        {
            return "Shading";
        }
        static const Ogre::String AttrHeightFade(void)
        {
            return "Height Fade";
        }
        static const Ogre::String AttrEdgeFade(void)
        {
            return "Edge Fade";
        }
        static const Ogre::String AttrNearFadeDistance(void)
        {
            return "Near Fade Distance";
        }
        static const Ogre::String AttrWindVelocity(void)
        {
            return "Wind Velocity";
        }
        static const Ogre::String AttrTurbulence(void)
        {
            return "Turbulence";
        }
        static const Ogre::String AttrBreathSpeed(void)
        {
            return "Breath Speed";
        }
        static const Ogre::String AttrRotationSpeed(void)
        {
            return "Rotation Speed";
        }
        static const Ogre::String AttrCategories(void)
        {
            return "Categories";
        }
        static const Ogre::String AttrStirStrength(void)
        {
            return "Stir Strength";
        }
        static const Ogre::String AttrStirRadius(void)
        {
            return "Stir Radius";
        }
        static const Ogre::String AttrSeed(void)
        {
            return "Seed";
        }
        static const Ogre::String AttrTexture(void)
        {
            return "Texture";
        }

    private:
        struct Puff
        {
            // Position inside the box without wind, 0 .. 1 of the area size (so changing 'Area Size' just scales the cloud)
            Ogre::Vector3 home;
            // Offset from stirring bodies, springs back to zero
            Ogre::Vector3 displacement;
            Ogre::Vector3 velocity;
            // 0 .. 1 between 'Puff Size Min' and 'Puff Size Max'
            Ogre::Real sizeFactor;
            Ogre::Real phase;
            Ogre::Real alpha;
            Ogre::Real shade;
            Ogre::Real rotation;
            // -1 .. 1 times 'Rotation Speed'
            Ogre::Real rotationFactor;
        };

        // Everything the render thread needs for one puff. Built on the logic thread, copied into the render closure.
        struct PuffDraw
        {
            Ogre::Vector3 position;
            Ogre::Real halfSize;
            Ogre::Real rotation;
            Ogre::Real alpha;
            Ogre::Real shade;
        };

        struct RenderLook
        {
            Ogre::Vector3 colour;
            Ogre::Real shading;
            Ogre::Real nearFadeDistance;
        };

    private:
        void createFog(void);
        void destroyFog(void);
        void seedPuffs(void);
        void refreshCandidates(void);
        void stirByBodies(Ogre::Real dt);
        void simulate(Ogre::Real dt);
        void getPuffWorld(const Puff& puff, Ogre::Vector3& outPosition, Ogre::Real& outFade) const;
        void buildDraws(std::vector<PuffDraw>& draws) const;
        void uploadInternal(const std::vector<PuffDraw>& draws, const RenderLook& look, Ogre::Camera* camera);
        Ogre::String getUpdateClosureId(void) const;

    private:
        Ogre::String name;
        std::vector<Puff> puffs;
        size_t builtPuffCount;
        Ogre::Vector3 areaCenter;
        Ogre::Vector3 windOffset;
        Ogre::Real totalTime;
        Ogre::Real densityFadeTarget;
        Ogre::Real densityFadeSpeed;
        std::vector<unsigned long> candidateIds;
        Ogre::Real candidateRefreshTimer;
        unsigned int categoryId;
        Ogre::SceneNode* fogNode;
        Ogre::ManualObject* manualObject;
        bool manualObjectBegun;
        Ogre::String datablockName;
        // Render thread only: sort order of the puffs, kept to avoid an allocation every frame
        std::vector<std::pair<Ogre::Real, unsigned int>> sortOrder;

        Variant* activated;
        Variant* areaSize;
        Variant* puffCount;
        Variant* puffSizeMin;
        Variant* puffSizeMax;
        Variant* fogColor;
        Variant* density;
        Variant* shading;
        Variant* heightFade;
        Variant* edgeFade;
        Variant* nearFadeDistance;
        Variant* windVelocity;
        Variant* turbulence;
        Variant* breathSpeed;
        Variant* rotationSpeed;
        Variant* categories;
        Variant* stirStrength;
        Variant* stirRadius;
        Variant* seed;
        Variant* textureName;
    };

}; // namespace end

#endif
