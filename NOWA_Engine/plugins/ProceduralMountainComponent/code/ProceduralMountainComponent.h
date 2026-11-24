/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef PROCEDURAL_MOUNTAIN_COMPONENT_H
#define PROCEDURAL_MOUNTAIN_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

namespace NOWA
{
    /**
     * @class ProceduralMountainComponent
     * @brief Procedurally generated background mountains and hills for 2.5D levels - a rocky range, a
     *        grassy hill, a snow peak, a desert mesa, a volcano or a jungle hill, picked by 'Style'.
     *
     * The mountain is a heightfield over the GameObject's local XZ plane, 'Width' along X, 'Depth' along Z,
     * growing 'Height' along +Y from y = 0 at its border. One or more peaks are spread along X, shaped by
     * 'Sharpness' (round dome to pointed cone) and roughened by value noise, optionally ridged (sharp crests),
     * terraced (mesa steps), cut flat (plateau) or hollowed out (crater).
     *
     * Two submeshes: the ROCK datablock everywhere, and the TOP datablock on every triangle that is flat
     * enough ('Top Slope') and high enough ('Top Start Height') - grass on the flat parts of a hill, snow above
     * the snow line, sand on a mesa plateau, the lava floor of a crater. The border between the two is broken
     * up by noise so it never runs along the grid.
     *
     * Like ProceduralDecorBandComponent nothing but the attributes is serialized: the geometry is a pure
     * function of them plus Seed. There is no collision: it is scenery behind the play plane. Walkable hills
     * are ProceduralBlockComponent / ProceduralPlatformBoundaryComponent work.
     *
     * Choosing a Style writes its preset into the shape and datablock attributes; every value can be tuned
     * afterwards, the Style only remembers where it started. "Custom" changes nothing.
     */
    class EXPORTED ProceduralMountainComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<ProceduralMountainComponent> ProceduralMountainComponentPtr;

    public:
        ProceduralMountainComponent();
        virtual ~ProceduralMountainComponent();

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
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void);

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
         * @see GameObjectComponent::isProcedural
         */
        virtual bool isProcedural(void) const override
        {
            return true;
        }

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("ProceduralMountainComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "ProceduralMountainComponent";
        }

        static bool canStaticAddComponent(GameObject* gameObject);

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Generates a background mountain or hill - rocky range, grass hill, snow peak, desert mesa,\n"
                   "volcano or jungle hill - for the empty space behind the play plane of a 2.5D level.\n\n"
                   "LAYOUT:\n"
                   "- The mountain stands on this GameObject's node: 'Width' along local X, 'Depth' along local Z,\n"
                   "  'Height' up along +Y. Its border lies at y = 0, so place the node on (or slightly below) the\n"
                   "  ground behind the level. Move, rotate and scale it like any other object.\n"
                   "- The mountain is closed all around: a flat bottom plate at y = 0 and, where a side is cut open,\n"
                   "  a wall down to the ground. It looks solid from every side, also from below.\n"
                   "- 'Front Half Only' builds only the half facing the camera (+Z) plus a little behind the ridge and\n"
                   "  closes the cut with a wall. Saves about half the triangles when nobody sees the back.\n\n"
                   "STYLE:\n"
                   "- 'Style' writes a preset into the shape and datablock attributes: Rocky Mountain, Grass Hill,\n"
                   "  Snow Peak, Desert Mesa, Volcano, Jungle Hill. Tune any value afterwards. 'Custom' changes nothing.\n\n"
                   "SHAPE:\n"
                   "- 'Peaks': number of summits along X. 'Peak Spread' how far they spread out (0 = all in the middle).\n"
                   "- 'Sharpness': 0 round dome (hill), 1 pointed cone (mountain, volcano).\n"
                   "- 'Roughness': how much noise breaks up the surface. 'Detail Size': size of the bumps in meters.\n"
                   "- 'Ridged': turns the noise into sharp crests and gullies - rock and snow mountains.\n"
                   "- 'Terraces': number of mesa steps, 0 = none. 'Plateau': cuts the top flat, 0 = none.\n"
                   "- 'Crater': hollows out the main summit, 0 = none. A crater floor is flat and high, so it gets the\n"
                   "  Top Datablock - lava with the Volcano style.\n"
                   "- 'Resolution': grid cells along X; along Z it follows the Width/Depth ratio.\n"
                   "- 'Seed' picks the layout. Same seed, same mountain, on every machine.\n\n"
                   "MATERIAL:\n"
                   "- 'Rock Datablock' covers everything, 'Top Datablock' (may be empty) the triangles at least 'Top Slope'\n"
                   "  flat (normal y, 0 = any slope, 1 = only level ground) and above 'Top Start Height' (fraction of the\n"
                   "  height, e.g. 0.6 = snow line). 'Top Edge Noise' frays the border between both.\n"
                   "- 'Brightness' multiplies the diffuse of both (cloned datablocks, originals untouched): 0.5-0.8 lets a\n"
                   "  mountain sink into the background, fog does the rest.\n"
                   "- UVs are projected from the front and from above at once (u = x, v = z - y), so front walls and\n"
                   "  flat tops are both mapped without stretching. 'UV Tiling' = repeats per meter.\n\n"
                   "No collision: this is scenery. For walkable hills use ProceduralBlockComponent.\n\n"
                   "LUA API:\n"
                   "- getProceduralMountainComponent() on a GameObject returns this component.\n"
                   "- setStyle(s), setSeed(s), setHeight(h), setBrightness(b), regenerate().\n";
        }

        static std::optional<NOWA::GameObjectTypeDescriptor> getStaticTypeDescriptor()
        {
            NOWA::GameObjectTypeDescriptor desc;
            desc.type = eType::ITEM;
            desc.displayName = "Mountain";
            desc.meshToDisplay = "Node.mesh";
            desc.needsMeshItem = false;
            desc.enterMeshModifyMode = false;
            desc.autoComponents = {"ProceduralMountainComponent"};
            desc.guardWithPluginCheck = true;
            return desc;
        }

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        virtual Ogre::String getClassName(void) const override
        {
            return "ProceduralMountainComponent";
        }

        virtual Ogre::String getParentClassName(void) const override
        {
            return "GameObjectComponent";
        }

        // ── Attribute access ─────────────────────────────────────────────────────────

        void setActivated(bool activated);

        bool isActivated(void) const;

        /**
         * @brief "Rocky Mountain", "Grass Hill", "Snow Peak", "Desert Mesa", "Volcano", "Jungle Hill" or "Custom".
         *        Writes the style's preset into the shape and datablock attributes and rebuilds.
         */
        void setStyle(const Ogre::String& style);

        Ogre::String getStyle(void) const;

        void setMountainWidth(Ogre::Real width);

        Ogre::Real getMountainWidth(void) const;

        void setMountainDepth(Ogre::Real depth);

        Ogre::Real getMountainDepth(void) const;

        void setHeight(Ogre::Real height);

        Ogre::Real getHeight(void) const;

        void setPeaks(int peaks);

        int getPeaks(void) const;

        void setPeakSpread(Ogre::Real spread);

        Ogre::Real getPeakSpread(void) const;

        void setSharpness(Ogre::Real sharpness);

        Ogre::Real getSharpness(void) const;

        void setRoughness(Ogre::Real roughness);

        Ogre::Real getRoughness(void) const;

        void setDetailSize(Ogre::Real detailSize);

        Ogre::Real getDetailSize(void) const;

        void setRidged(Ogre::Real ridged);

        Ogre::Real getRidged(void) const;

        void setTerraces(int terraces);

        int getTerraces(void) const;

        void setPlateau(Ogre::Real plateau);

        Ogre::Real getPlateau(void) const;

        void setCrater(Ogre::Real crater);

        Ogre::Real getCrater(void) const;

        void setResolution(int resolution);

        int getResolution(void) const;

        void setFrontHalfOnly(bool frontHalfOnly);

        bool getFrontHalfOnly(void) const;

        void setSeed(int seed);

        int getSeed(void) const;

        void setRockDatablock(const Ogre::String& datablockName);

        Ogre::String getRockDatablock(void) const;

        void setTopDatablock(const Ogre::String& datablockName);

        Ogre::String getTopDatablock(void) const;

        void setTopSlope(Ogre::Real topSlope);

        Ogre::Real getTopSlope(void) const;

        void setTopStartHeight(Ogre::Real topStartHeight);

        Ogre::Real getTopStartHeight(void) const;

        void setTopEdgeNoise(Ogre::Real topEdgeNoise);

        Ogre::Real getTopEdgeNoise(void) const;

        /**
         * @brief Diffuse multiplier for both datablocks. Material only, no rebuild.
         */
        void setBrightness(Ogre::Real brightness);

        Ogre::Real getBrightness(void) const;

        void setUVTiling(const Ogre::Vector2& tiling);

        Ogre::Vector2 getUVTiling(void) const;

        /**
         * @brief Whether the flat ground around the mountain (the border at height 0) is built. Off: only the raised mountain plus a bottom
         *        under it, nothing sticks out flat on the ground (e.g. a canyon standing in the play plane, towards the camera).
         */
        void setGroundPlane(bool groundPlane);

        bool getGroundPlane(void) const;

        /**
         * @brief Rebuilds the mountain. Every setter that changes geometry already does this, so it is only
         *        needed to collapse several changes made from Lua into one rebuild.
         */
        void regenerate(void);

    public:
        // Static attribute names
        static Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static Ogre::String AttrStyle(void)
        {
            return "Style";
        }
        static Ogre::String AttrWidth(void)
        {
            return "Width";
        }
        static Ogre::String AttrDepth(void)
        {
            return "Depth";
        }
        static Ogre::String AttrHeight(void)
        {
            return "Height";
        }
        static Ogre::String AttrPeaks(void)
        {
            return "Peaks";
        }
        static Ogre::String AttrPeakSpread(void)
        {
            return "Peak Spread";
        }
        static Ogre::String AttrSharpness(void)
        {
            return "Sharpness";
        }
        static Ogre::String AttrRoughness(void)
        {
            return "Roughness";
        }
        static Ogre::String AttrDetailSize(void)
        {
            return "Detail Size";
        }
        static Ogre::String AttrRidged(void)
        {
            return "Ridged";
        }
        static Ogre::String AttrTerraces(void)
        {
            return "Terraces";
        }
        static Ogre::String AttrPlateau(void)
        {
            return "Plateau";
        }
        static Ogre::String AttrCrater(void)
        {
            return "Crater";
        }
        static Ogre::String AttrResolution(void)
        {
            return "Resolution";
        }
        static Ogre::String AttrFrontHalfOnly(void)
        {
            return "Front Half Only";
        }
        static Ogre::String AttrSeed(void)
        {
            return "Seed";
        }
        static Ogre::String AttrRockDatablock(void)
        {
            return "Rock Datablock";
        }
        static Ogre::String AttrTopDatablock(void)
        {
            return "Top Datablock";
        }
        static Ogre::String AttrTopSlope(void)
        {
            return "Top Slope";
        }
        static Ogre::String AttrTopStartHeight(void)
        {
            return "Top Start Height";
        }
        static Ogre::String AttrTopEdgeNoise(void)
        {
            return "Top Edge Noise";
        }
        static Ogre::String AttrBrightness(void)
        {
            return "Brightness";
        }
        static Ogre::String AttrUVTiling(void)
        {
            return "UV Tiling";
        }
        static Ogre::String AttrGroundPlane(void)
        {
            return "Ground Plane";
        }

    private:
        /**
         * @brief Writes the preset of the given style into the attribute Variants, without rebuilding.
         *        "Custom" (or an unknown name) leaves everything as it is.
         */
        void applyStylePreset(const Ogre::String& style);

        /**
         * @brief Normalised height 0..1 (above 1 only through noise) at u, v in -1..1 across Width and Depth.
         *        The single place the shape is defined.
         */
        Ogre::Real sampleHeight(Ogre::Real u, Ogre::Real v) const;

        /**
         * @brief Fills the per-submesh vertex and index buffers from the current attributes. Pure CPU work,
         *        safe on the logic thread.
         */
        void buildGeometry(void);

        void createMountainMesh(void);

        void createMountainMeshInternal(const std::vector<std::vector<float>>& partVerts, const std::vector<std::vector<Ogre::uint32>>& partInds);

        void destroyMountainMesh(void);

        /**
         * @brief Clones the rock and top datablock once each and scales the clone's diffuse by Brightness,
         *        so the originals and everything else using them stay untouched. Render thread only.
         */
        void applyDatablocks(void);

        /**
         * @brief Points the submeshes back at the sources and drops the clones. Render thread only.
         */
        void destroyClonedDatablocks(void);

    private:
        Ogre::String name;

        // Attributes
        Variant* activated;
        Variant* style;
        Variant* mountainWidth;
        Variant* mountainDepth;
        Variant* height;
        Variant* peaks;
        Variant* peakSpread;
        Variant* sharpness;
        Variant* roughness;
        Variant* detailSize;
        Variant* ridged;
        Variant* terraces;
        Variant* plateau;
        Variant* crater;
        Variant* resolution;
        Variant* frontHalfOnly;
        Variant* seed;
        Variant* rockDatablock;
        Variant* topDatablock;
        Variant* topSlope;
        Variant* topStartHeight;
        Variant* topEdgeNoise;
        Variant* brightness;
        Variant* uvTiling;
        Variant* groundPlane;

        // Part 0 = rock, part 1 = top. 8 floats per vertex: position, normal, uv.
        std::vector<std::vector<float>> partVertices;
        std::vector<std::vector<Ogre::uint32>> partIndices;

        Ogre::MeshPtr mountainMesh;
        Ogre::Item* mountainItem;

        // For each submesh of the item: which part it is (0 rock, 1 top). An empty part gets no submesh.
        std::vector<int> subMeshParts;

        // Names of the datablock clones currently alive, per submesh, and the sources they came from.
        std::vector<Ogre::String> clonedDatablockNames;
        std::vector<Ogre::String> clonedSourceNames;
    };

} // namespace NOWA

#endif
