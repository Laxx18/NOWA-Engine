/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#include "NOWAPrecompiled.h"
#include "ProceduralMountainComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsArtifactComponent.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/Helper.h"
#include "utilities/MathHelper.h"
#include "utilities/XMLConverter.h"

#include "RenderQueueEnums.h"

#include "OgreHlmsManager.h"
#include "OgreHlmsPbs.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreItem.h"
#include "OgreMesh2.h"
#include "OgreMeshManager2.h"
#include "OgreSubMesh2.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"

#include "OgreAbiUtils.h"

// =============================================================================
// ProceduralMountainComponent - background mountains and hills for 2.5D levels.
//
// Built like ProceduralDecorBandComponent: no path, no mouse editing, no serialized geometry. The
// mountain is a heightfield over local XZ, defined in one function (sampleHeight), and split into a
// rock and a top submesh by slope and height. Attributes plus Seed reproduce it exactly.
// =============================================================================

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    namespace
    {
        const Ogre::String STYLE_ROCKY_MOUNTAIN = "Rocky Mountain";
        const Ogre::String STYLE_GRASS_HILL = "Grass Hill";
        const Ogre::String STYLE_SNOW_PEAK = "Snow Peak";
        const Ogre::String STYLE_DESERT_MESA = "Desert Mesa";
        const Ogre::String STYLE_VOLCANO = "Volcano";
        const Ogre::String STYLE_JUNGLE_HILL = "Jungle Hill";
        const Ogre::String STYLE_CUSTOM = "Custom";

        // Deterministic hash in 0..1, the same on every machine and in every run. Plain integer mixing rather
        // than std::rand or a distribution, because those depend on library version and on call order.
        inline Ogre::Real mountainHash(int a, int b, int c)
        {
            uint32_t h = static_cast<uint32_t>(a) * 374761393u + static_cast<uint32_t>(b) * 668265263u + static_cast<uint32_t>(c) * 2246822519u;
            h = (h ^ (h >> 13)) * 1274126177u;
            h ^= (h >> 16);

            return static_cast<Ogre::Real>(h & 0x00FFFFFFu) / static_cast<Ogre::Real>(0x01000000u);
        }

        // Smoothstep interpolated 2D value noise in 0..1.
        inline Ogre::Real mountainValueNoise(Ogre::Real x, Ogre::Real y, int lane)
        {
            const int x0 = static_cast<int>(std::floor(x));
            const int y0 = static_cast<int>(std::floor(y));
            const Ogre::Real fx = x - static_cast<Ogre::Real>(x0);
            const Ogre::Real fy = y - static_cast<Ogre::Real>(y0);

            const Ogre::Real sx = fx * fx * (3.0f - 2.0f * fx);
            const Ogre::Real sy = fy * fy * (3.0f - 2.0f * fy);

            const Ogre::Real a = mountainHash(x0, y0, lane);
            const Ogre::Real b = mountainHash(x0 + 1, y0, lane);
            const Ogre::Real c = mountainHash(x0, y0 + 1, lane);
            const Ogre::Real d = mountainHash(x0 + 1, y0 + 1, lane);

            const Ogre::Real ab = a + (b - a) * sx;
            const Ogre::Real cd = c + (d - c) * sx;

            return ab + (cd - ab) * sy;
        }

        // Four octaves, normalised to 0..1.
        inline Ogre::Real mountainFbm(Ogre::Real x, Ogre::Real y, int lane)
        {
            Ogre::Real sum = 0.0f;
            Ogre::Real amplitude = 1.0f;
            Ogre::Real frequency = 1.0f;
            Ogre::Real total = 0.0f;

            for (int octave = 0; octave < 4; ++octave)
            {
                sum += amplitude * mountainValueNoise(x * frequency, y * frequency, lane + octave * 131);
                total += amplitude;
                amplitude *= 0.5f;
                frequency *= 2.1f;
            }

            return (total > 0.0f) ? sum / total : 0.0f;
        }

        // 1 at or inside 'inner', 0 at or beyond 'outer', smooth in between.
        inline Ogre::Real mountainFade(Ogre::Real x, Ogre::Real inner, Ogre::Real outer)
        {
            if (x <= inner)
            {
                return 1.0f;
            }
            if (x >= outer)
            {
                return 0.0f;
            }
            const Ogre::Real t = (outer - x) / (outer - inner);
            return t * t * (3.0f - 2.0f * t);
        }

        // Profile of one peak over its normalised distance d: round dome at sharpness 0, slightly concave
        // cone (the way real mountain flanks run out) at sharpness 1.
        inline Ogre::Real mountainPeakShape(Ogre::Real d, Ogre::Real sharpness)
        {
            if (d >= 1.0f)
            {
                return 0.0f;
            }
            const Ogre::Real dome = 0.5f * (1.0f + std::cos(Ogre::Math::PI * d));
            const Ogre::Real cone = std::pow(1.0f - d, 1.25f);
            return dome + (cone - dome) * sharpness;
        }

        struct MountainPeak
        {
            Ogre::Real centreU;
            Ogre::Real radiusU;
            Ogre::Real radiusV;
            Ogre::Real height;
        };

        // The peaks of the current attributes. Index 'mainIndex' is the highest one, the one a crater is cut into.
        std::vector<MountainPeak> mountainPeaks(int peakCount, Ogre::Real spread, int baseSeed, int& mainIndex)
        {
            std::vector<MountainPeak> result;
            const int count = std::max(1, peakCount);
            mainIndex = count / 2;

            for (int k = 0; k < count; ++k)
            {
                MountainPeak peak;

                // Evenly spaced across the width, pulled together by Peak Spread and shifted a little at random
                const Ogre::Real slot = (count > 1) ? (-1.0f + (2.0f * static_cast<Ogre::Real>(k) + 1.0f) / static_cast<Ogre::Real>(count)) : 0.0f;
                peak.centreU = spread * (slot * 0.75f + (mountainHash(k, 1, baseSeed) - 0.5f) * 0.4f / static_cast<Ogre::Real>(count));

                // Wide enough that neighbours overlap into one range instead of standing as separate cones
                peak.radiusU = std::min(1.0f, (1.0f + 0.5f * mountainHash(k, 2, baseSeed)) / (1.0f + static_cast<Ogre::Real>(count - 1) * spread * 0.55f));
                peak.radiusV = 0.85f + 0.15f * mountainHash(k, 3, baseSeed);
                peak.height = (k == mainIndex) ? 1.0f : (0.5f + 0.35f * mountainHash(k, 4, baseSeed));

                result.push_back(peak);
            }

            return result;
        }
    } // namespace

    ProceduralMountainComponent::ProceduralMountainComponent() :
        GameObjectComponent(),
        name("ProceduralMountainComponent"),
        activated(new Variant(ProceduralMountainComponent::AttrActivated(), true, this->attributes)),
        style(new Variant(ProceduralMountainComponent::AttrStyle(), std::vector<Ogre::String>{STYLE_ROCKY_MOUNTAIN, STYLE_GRASS_HILL, STYLE_SNOW_PEAK, STYLE_DESERT_MESA, STYLE_VOLCANO, STYLE_JUNGLE_HILL, STYLE_CUSTOM}, this->attributes)),
        mountainWidth(new Variant(ProceduralMountainComponent::AttrWidth(), 80.0f, this->attributes)),
        mountainDepth(new Variant(ProceduralMountainComponent::AttrDepth(), 30.0f, this->attributes)),
        height(new Variant(ProceduralMountainComponent::AttrHeight(), 30.0f, this->attributes)),
        peaks(new Variant(ProceduralMountainComponent::AttrPeaks(), 3, this->attributes)),
        peakSpread(new Variant(ProceduralMountainComponent::AttrPeakSpread(), 0.6f, this->attributes)),
        sharpness(new Variant(ProceduralMountainComponent::AttrSharpness(), 0.8f, this->attributes)),
        roughness(new Variant(ProceduralMountainComponent::AttrRoughness(), 0.55f, this->attributes)),
        detailSize(new Variant(ProceduralMountainComponent::AttrDetailSize(), 10.0f, this->attributes)),
        ridged(new Variant(ProceduralMountainComponent::AttrRidged(), 0.75f, this->attributes)),
        terraces(new Variant(ProceduralMountainComponent::AttrTerraces(), 0, this->attributes)),
        plateau(new Variant(ProceduralMountainComponent::AttrPlateau(), 0.0f, this->attributes)),
        crater(new Variant(ProceduralMountainComponent::AttrCrater(), 0.0f, this->attributes)),
        resolution(new Variant(ProceduralMountainComponent::AttrResolution(), 128, this->attributes)),
        frontHalfOnly(new Variant(ProceduralMountainComponent::AttrFrontHalfOnly(), false, this->attributes)),
        seed(new Variant(ProceduralMountainComponent::AttrSeed(), 1337, this->attributes)),
        rockDatablock(new Variant(ProceduralMountainComponent::AttrRockDatablock(), Ogre::String("blockSandstone"), this->attributes)),
        topDatablock(new Variant(ProceduralMountainComponent::AttrTopDatablock(), Ogre::String("blockGrassTop"), this->attributes)),
        topSlope(new Variant(ProceduralMountainComponent::AttrTopSlope(), 0.85f, this->attributes)),
        topStartHeight(new Variant(ProceduralMountainComponent::AttrTopStartHeight(), 0.0f, this->attributes)),
        topEdgeNoise(new Variant(ProceduralMountainComponent::AttrTopEdgeNoise(), 0.5f, this->attributes)),
        brightness(new Variant(ProceduralMountainComponent::AttrBrightness(), 1.0f, this->attributes)),
        uvTiling(new Variant(ProceduralMountainComponent::AttrUVTiling(), Ogre::Vector2(0.1f, 0.1f), this->attributes)),
        groundPlane(new Variant(ProceduralMountainComponent::AttrGroundPlane(), true, this->attributes)),
        mountainItem(nullptr)
    {
        this->style->setDescription("Writes a preset into the shape and datablock attributes. Tune any value afterwards.\n"
                                    "Rocky Mountain: ridged rock range, grass only on the flat spots.\n"
                                    "Grass Hill: round, soft hills covered in grass.\n"
                                    "Snow Peak: sharp ridged peaks, snow above the snow line.\n"
                                    "Desert Mesa: terraced table mountains with a flat sandy top.\n"
                                    "Volcano: one cone with a crater, lava on the crater floor.\n"
                                    "Jungle Hill: bumpy hills with moss on top.\n"
                                    "Custom: changes nothing.");

        this->mountainWidth->setDescription("Extent along local X in meters, centred on the node.");
        this->mountainWidth->setConstraints(1.0f, 5000.0f);

        this->mountainDepth->setDescription("Extent along local Z in meters, centred on the node. The camera side is +Z.");
        this->mountainDepth->setConstraints(1.0f, 5000.0f);

        this->height->setDescription("Height of the highest peak in meters, before noise.");
        this->height->setConstraints(0.1f, 2000.0f);

        this->peaks->setDescription("Number of summits along X.");
        this->peaks->setConstraints(1, 16);

        this->peakSpread->setDescription("How far the summits spread out along X, 0 = all in the middle, 1 = across the whole width.");
        this->peakSpread->setConstraints(0.0f, 1.0f);

        this->sharpness->setDescription("0 = round dome (hill), 1 = pointed cone (mountain, volcano).");
        this->sharpness->setConstraints(0.0f, 1.0f);

        this->roughness->setDescription("How much the noise breaks up the surface, 0 = perfectly smooth.");
        this->roughness->setConstraints(0.0f, 1.0f);

        this->detailSize->setDescription("Size of the noise bumps in meters. Smaller = more, finer detail.");
        this->detailSize->setConstraints(0.5f, 1000.0f);

        this->ridged->setDescription("0 = soft bumps, 1 = sharp crests and gullies, as on rock and snow mountains.");
        this->ridged->setConstraints(0.0f, 1.0f);

        this->terraces->setDescription("Number of mesa steps, 0 = none.");
        this->terraces->setConstraints(0, 32);

        this->plateau->setDescription("Cuts the summits flat, 0 = none, 1 = cut at 40% of the height.");
        this->plateau->setConstraints(0.0f, 1.0f);

        this->crater->setDescription("Hollows out the highest summit, 0 = none. The flat crater floor gets the Top Datablock.");
        this->crater->setConstraints(0.0f, 1.0f);

        this->resolution->setDescription("Grid cells along X; along Z it follows the Width/Depth ratio. 128 gives about 12k triangles (8k with Front Half Only).");
        this->resolution->setConstraints(8, 512);

        this->frontHalfOnly->setDescription("Builds only the side facing the camera (+Z) plus a little behind the ridge, the cut is closed with a wall down to the ground. Saves about half the triangles when nobody sees the back.");

        this->seed->setDescription("Picks the layout. The same seed always gives the same mountain on every machine.");

        this->rockDatablock->setDescription("PBS datablock for the whole mountain.");

        this->topDatablock->setDescription("PBS datablock for the flat and high parts (grass, snow, sand, lava). Empty = rock everywhere.");

        this->topSlope->setDescription("How flat a triangle must be for the Top Datablock (normal y): 0 = any slope, 0.85 = only fairly flat ground, 1 = only level ground.");
        this->topSlope->setConstraints(0.0f, 1.0f);

        this->topStartHeight->setDescription("Fraction of the height from which on the Top Datablock may appear: 0 = from the foot, 0.6 = snow line at 60%.");
        this->topStartHeight->setConstraints(0.0f, 1.0f);

        this->topEdgeNoise->setDescription("Frays the border between rock and top, 0 = clean line, 1 = very ragged.");
        this->topEdgeNoise->setConstraints(0.0f, 1.0f);

        this->brightness->setDescription("Diffuse multiplier for both datablocks. 0.5 to 0.8 lets a mountain sink into the background. The datablocks are cloned, the originals stay untouched.");
        this->brightness->setConstraints(0.0f, 4.0f);

        this->groundPlane->setDescription("Builds the flat ground around the mountain (where the height is 0) and the bottom plate over the whole footprint. "
                                          "Off: only the raised mountain and a bottom under it, nothing lies flat on the ground around it (canyons in the play plane).");
        this->uvTiling->setDescription("Texture repeats per meter. u runs along x, v along z - y, so front walls and flat tops are both mapped without stretching.");
    }

    ProceduralMountainComponent::~ProceduralMountainComponent()
    {
    }

    void ProceduralMountainComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<ProceduralMountainComponent>(ProceduralMountainComponent::getStaticClassId(), ProceduralMountainComponent::getStaticClassName());
    }

    void ProceduralMountainComponent::initialise()
    {
    }

    void ProceduralMountainComponent::shutdown()
    {
    }

    void ProceduralMountainComponent::uninstall()
    {
    }

    const Ogre::String& ProceduralMountainComponent::getName() const
    {
        return this->name;
    }

    void ProceduralMountainComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool ProceduralMountainComponent::canStaticAddComponent(GameObject* gameObject)
    {
        return false;
    }

    bool ProceduralMountainComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        // The style is read as a plain value: its preset was applied when it was chosen and the tuned values follow below.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrStyle())
        {
            this->style->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrWidth())
        {
            this->mountainWidth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 80.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrDepth())
        {
            this->mountainDepth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 30.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrHeight())
        {
            this->height->setValue(XMLConverter::getAttribReal(propertyElement, "data", 30.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrPeaks())
        {
            this->peaks->setValue(XMLConverter::getAttribInt(propertyElement, "data", 3));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrPeakSpread())
        {
            this->peakSpread->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.6f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrSharpness())
        {
            this->sharpness->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.8f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrRoughness())
        {
            this->roughness->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.55f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrDetailSize())
        {
            this->detailSize->setValue(XMLConverter::getAttribReal(propertyElement, "data", 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrRidged())
        {
            this->ridged->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.75f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrTerraces())
        {
            this->terraces->setValue(XMLConverter::getAttribInt(propertyElement, "data", 0));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrPlateau())
        {
            this->plateau->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrCrater())
        {
            this->crater->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrResolution())
        {
            this->resolution->setValue(XMLConverter::getAttribInt(propertyElement, "data", 128));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrFrontHalfOnly())
        {
            this->frontHalfOnly->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrSeed())
        {
            this->seed->setValue(XMLConverter::getAttribInt(propertyElement, "data", 1337));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrRockDatablock())
        {
            this->rockDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data", ""));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrTopDatablock())
        {
            this->topDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data", ""));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrTopSlope())
        {
            this->topSlope->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.85f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrTopStartHeight())
        {
            this->topStartHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrTopEdgeNoise())
        {
            this->topEdgeNoise->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrBrightness())
        {
            this->brightness->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrUVTiling())
        {
            this->uvTiling->setValue(XMLConverter::getAttribVector2(propertyElement, "data", Ogre::Vector2(0.1f, 0.1f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Older scenes do not have it: with ground, as before.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralMountainComponent::AttrGroundPlane())
        {
            this->groundPlane->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    void ProceduralMountainComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        GameObjectComponent::writeXML(propertiesXML, doc);

        auto writeProperty = [&doc, propertiesXML](const char* type, const Ogre::String& attrName, char* data)
        {
            xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", type));
            propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(attrName.c_str())));
            propertyXML->append_attribute(doc.allocate_attribute("data", data));
            propertiesXML->append_node(propertyXML);
        };

        // Attributes only, in the order init() reads them. The geometry is a pure function of them plus Seed.
        writeProperty("12", ProceduralMountainComponent::AttrActivated(), XMLConverter::ConvertString(doc, this->activated->getBool()));
        writeProperty("7", ProceduralMountainComponent::AttrStyle(), XMLConverter::ConvertString(doc, this->style->getListSelectedValue()));
        writeProperty("6", ProceduralMountainComponent::AttrWidth(), XMLConverter::ConvertString(doc, this->mountainWidth->getReal()));
        writeProperty("6", ProceduralMountainComponent::AttrDepth(), XMLConverter::ConvertString(doc, this->mountainDepth->getReal()));
        writeProperty("6", ProceduralMountainComponent::AttrHeight(), XMLConverter::ConvertString(doc, this->height->getReal()));
        writeProperty("2", ProceduralMountainComponent::AttrPeaks(), XMLConverter::ConvertString(doc, this->peaks->getInt()));
        writeProperty("6", ProceduralMountainComponent::AttrPeakSpread(), XMLConverter::ConvertString(doc, this->peakSpread->getReal()));
        writeProperty("6", ProceduralMountainComponent::AttrSharpness(), XMLConverter::ConvertString(doc, this->sharpness->getReal()));
        writeProperty("6", ProceduralMountainComponent::AttrRoughness(), XMLConverter::ConvertString(doc, this->roughness->getReal()));
        writeProperty("6", ProceduralMountainComponent::AttrDetailSize(), XMLConverter::ConvertString(doc, this->detailSize->getReal()));
        writeProperty("6", ProceduralMountainComponent::AttrRidged(), XMLConverter::ConvertString(doc, this->ridged->getReal()));
        writeProperty("2", ProceduralMountainComponent::AttrTerraces(), XMLConverter::ConvertString(doc, this->terraces->getInt()));
        writeProperty("6", ProceduralMountainComponent::AttrPlateau(), XMLConverter::ConvertString(doc, this->plateau->getReal()));
        writeProperty("6", ProceduralMountainComponent::AttrCrater(), XMLConverter::ConvertString(doc, this->crater->getReal()));
        writeProperty("2", ProceduralMountainComponent::AttrResolution(), XMLConverter::ConvertString(doc, this->resolution->getInt()));
        writeProperty("12", ProceduralMountainComponent::AttrFrontHalfOnly(), XMLConverter::ConvertString(doc, this->frontHalfOnly->getBool()));
        writeProperty("2", ProceduralMountainComponent::AttrSeed(), XMLConverter::ConvertString(doc, this->seed->getInt()));
        writeProperty("7", ProceduralMountainComponent::AttrRockDatablock(), XMLConverter::ConvertString(doc, this->rockDatablock->getString()));
        writeProperty("7", ProceduralMountainComponent::AttrTopDatablock(), XMLConverter::ConvertString(doc, this->topDatablock->getString()));
        writeProperty("6", ProceduralMountainComponent::AttrTopSlope(), XMLConverter::ConvertString(doc, this->topSlope->getReal()));
        writeProperty("6", ProceduralMountainComponent::AttrTopStartHeight(), XMLConverter::ConvertString(doc, this->topStartHeight->getReal()));
        writeProperty("6", ProceduralMountainComponent::AttrTopEdgeNoise(), XMLConverter::ConvertString(doc, this->topEdgeNoise->getReal()));
        writeProperty("6", ProceduralMountainComponent::AttrBrightness(), XMLConverter::ConvertString(doc, this->brightness->getReal()));
        writeProperty("8", ProceduralMountainComponent::AttrUVTiling(), XMLConverter::ConvertString(doc, this->uvTiling->getVector2()));
        writeProperty("12", ProceduralMountainComponent::AttrGroundPlane(), XMLConverter::ConvertString(doc, this->groundPlane->getBool()));
    }

    GameObjectCompPtr ProceduralMountainComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        ProceduralMountainComponentPtr clonedCompPtr(boost::make_shared<ProceduralMountainComponent>());

        clonedCompPtr->setOwner(clonedGameObjectPtr);

        // Straight onto the Variants, not through the setters: a setter rebuilds against a GameObject that is not
        // initialised yet. The single build happens in postInit.
        clonedCompPtr->activated->setValue(this->activated->getBool());
        clonedCompPtr->style->setListSelectedValue(this->style->getListSelectedValue());
        clonedCompPtr->mountainWidth->setValue(this->mountainWidth->getReal());
        clonedCompPtr->mountainDepth->setValue(this->mountainDepth->getReal());
        clonedCompPtr->height->setValue(this->height->getReal());
        clonedCompPtr->peaks->setValue(this->peaks->getInt());
        clonedCompPtr->peakSpread->setValue(this->peakSpread->getReal());
        clonedCompPtr->sharpness->setValue(this->sharpness->getReal());
        clonedCompPtr->roughness->setValue(this->roughness->getReal());
        clonedCompPtr->detailSize->setValue(this->detailSize->getReal());
        clonedCompPtr->ridged->setValue(this->ridged->getReal());
        clonedCompPtr->terraces->setValue(this->terraces->getInt());
        clonedCompPtr->plateau->setValue(this->plateau->getReal());
        clonedCompPtr->crater->setValue(this->crater->getReal());
        clonedCompPtr->resolution->setValue(this->resolution->getInt());
        clonedCompPtr->frontHalfOnly->setValue(this->frontHalfOnly->getBool());
        clonedCompPtr->seed->setValue(this->seed->getInt());
        clonedCompPtr->rockDatablock->setValue(this->rockDatablock->getString());
        clonedCompPtr->topDatablock->setValue(this->topDatablock->getString());
        clonedCompPtr->topSlope->setValue(this->topSlope->getReal());
        clonedCompPtr->topStartHeight->setValue(this->topStartHeight->getReal());
        clonedCompPtr->topEdgeNoise->setValue(this->topEdgeNoise->getReal());
        clonedCompPtr->brightness->setValue(this->brightness->getReal());
        clonedCompPtr->uvTiling->setValue(this->uvTiling->getVector2());
        clonedCompPtr->groundPlane->setValue(this->groundPlane->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));

        return clonedCompPtr;
    }

    bool ProceduralMountainComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralMountainComponent] Init mountain for game object: " + this->gameObjectPtr->getName());

        // Nothing to wait for: the mountain depends on its own attributes only.
        this->regenerate();

        return true;
    }

    bool ProceduralMountainComponent::connect(void)
    {
        return true;
    }

    bool ProceduralMountainComponent::disconnect(void)
    {
        return true;
    }

    void ProceduralMountainComponent::onRemoveComponent(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralMountainComponent] Removing mountain for game object: " + this->gameObjectPtr->getName());

        // Destroys the clones first, while the Item still exists to be pointed away from them
        this->destroyMountainMesh();

        GameObjectComponent::onRemoveComponent();
    }

    void ProceduralMountainComponent::update(Ogre::Real dt, bool notSimulating)
    {
    }

    void ProceduralMountainComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (ProceduralMountainComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (ProceduralMountainComponent::AttrStyle() == attribute->getName())
        {
            this->setStyle(attribute->getListSelectedValue());
        }
        else if (ProceduralMountainComponent::AttrWidth() == attribute->getName())
        {
            this->setMountainWidth(attribute->getReal());
        }
        else if (ProceduralMountainComponent::AttrDepth() == attribute->getName())
        {
            this->setMountainDepth(attribute->getReal());
        }
        else if (ProceduralMountainComponent::AttrHeight() == attribute->getName())
        {
            this->setHeight(attribute->getReal());
        }
        else if (ProceduralMountainComponent::AttrPeaks() == attribute->getName())
        {
            this->setPeaks(attribute->getInt());
        }
        else if (ProceduralMountainComponent::AttrPeakSpread() == attribute->getName())
        {
            this->setPeakSpread(attribute->getReal());
        }
        else if (ProceduralMountainComponent::AttrSharpness() == attribute->getName())
        {
            this->setSharpness(attribute->getReal());
        }
        else if (ProceduralMountainComponent::AttrRoughness() == attribute->getName())
        {
            this->setRoughness(attribute->getReal());
        }
        else if (ProceduralMountainComponent::AttrDetailSize() == attribute->getName())
        {
            this->setDetailSize(attribute->getReal());
        }
        else if (ProceduralMountainComponent::AttrRidged() == attribute->getName())
        {
            this->setRidged(attribute->getReal());
        }
        else if (ProceduralMountainComponent::AttrTerraces() == attribute->getName())
        {
            this->setTerraces(attribute->getInt());
        }
        else if (ProceduralMountainComponent::AttrPlateau() == attribute->getName())
        {
            this->setPlateau(attribute->getReal());
        }
        else if (ProceduralMountainComponent::AttrCrater() == attribute->getName())
        {
            this->setCrater(attribute->getReal());
        }
        else if (ProceduralMountainComponent::AttrResolution() == attribute->getName())
        {
            this->setResolution(attribute->getInt());
        }
        else if (ProceduralMountainComponent::AttrFrontHalfOnly() == attribute->getName())
        {
            this->setFrontHalfOnly(attribute->getBool());
        }
        else if (ProceduralMountainComponent::AttrGroundPlane() == attribute->getName())
        {
            this->setGroundPlane(attribute->getBool());
        }
        else if (ProceduralMountainComponent::AttrSeed() == attribute->getName())
        {
            this->setSeed(attribute->getInt());
        }
        else if (ProceduralMountainComponent::AttrRockDatablock() == attribute->getName())
        {
            this->setRockDatablock(attribute->getString());
        }
        else if (ProceduralMountainComponent::AttrTopDatablock() == attribute->getName())
        {
            this->setTopDatablock(attribute->getString());
        }
        else if (ProceduralMountainComponent::AttrTopSlope() == attribute->getName())
        {
            this->setTopSlope(attribute->getReal());
        }
        else if (ProceduralMountainComponent::AttrTopStartHeight() == attribute->getName())
        {
            this->setTopStartHeight(attribute->getReal());
        }
        else if (ProceduralMountainComponent::AttrTopEdgeNoise() == attribute->getName())
        {
            this->setTopEdgeNoise(attribute->getReal());
        }
        else if (ProceduralMountainComponent::AttrBrightness() == attribute->getName())
        {
            this->setBrightness(attribute->getReal());
        }
        else if (ProceduralMountainComponent::AttrUVTiling() == attribute->getName())
        {
            this->setUVTiling(attribute->getVector2());
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Styles
    ///////////////////////////////////////////////////////////////////////////////////////////////

    void ProceduralMountainComponent::applyStylePreset(const Ogre::String& styleName)
    {
        // height, peaks, spread, sharpness, roughness, detail, ridged, terraces, plateau, crater, top slope, top start, rock, top
        struct Preset
        {
            Ogre::Real height;
            int peaks;
            Ogre::Real spread;
            Ogre::Real sharpness;
            Ogre::Real roughness;
            Ogre::Real detail;
            Ogre::Real ridged;
            int terraces;
            Ogre::Real plateau;
            Ogre::Real crater;
            Ogre::Real topSlope;
            Ogre::Real topStart;
            const char* rock;
            const char* top;
        };

        Preset preset;

        if (STYLE_ROCKY_MOUNTAIN == styleName)
        {
            preset = {30.0f, 3, 0.6f, 0.8f, 0.55f, 10.0f, 0.75f, 0, 0.0f, 0.0f, 0.78f, 0.0f, "blockSandstone", "blockGrassTop"};
        }
        else if (STYLE_GRASS_HILL == styleName)
        {
            preset = {14.0f, 2, 0.5f, 0.1f, 0.2f, 14.0f, 0.0f, 0, 0.0f, 0.0f, 0.35f, 0.0f, "blockGrassCap", "blockGrassTop"};
        }
        else if (STYLE_SNOW_PEAK == styleName)
        {
            preset = {45.0f, 3, 0.55f, 0.95f, 0.6f, 12.0f, 0.85f, 0, 0.0f, 0.0f, 0.3f, 0.55f, "blockJungleBasalt", "blockSnow"};
        }
        else if (STYLE_DESERT_MESA == styleName)
        {
            preset = {18.0f, 2, 0.5f, 0.3f, 0.25f, 12.0f, 0.2f, 4, 0.35f, 0.0f, 0.8f, 0.0f, "blockDesertStrata", "blockDesertSand"};
        }
        else if (STYLE_VOLCANO == styleName)
        {
            preset = {35.0f, 1, 0.0f, 1.0f, 0.35f, 10.0f, 0.5f, 0, 0.0f, 0.6f, 0.9f, 0.45f, "blockVolcanicBasalt", "blockVolcanicCap"};
        }
        else if (STYLE_JUNGLE_HILL == styleName)
        {
            preset = {14.0f, 3, 0.7f, 0.35f, 0.35f, 9.0f, 0.2f, 0, 0.0f, 0.0f, 0.45f, 0.0f, "blockJungleBasalt", "blockJungleMoss"};
        }
        else
        {
            // Custom: the current values stay
            return;
        }

        this->height->setValue(preset.height);
        this->peaks->setValue(preset.peaks);
        this->peakSpread->setValue(preset.spread);
        this->sharpness->setValue(preset.sharpness);
        this->roughness->setValue(preset.roughness);
        this->detailSize->setValue(preset.detail);
        this->ridged->setValue(preset.ridged);
        this->terraces->setValue(preset.terraces);
        this->plateau->setValue(preset.plateau);
        this->crater->setValue(preset.crater);
        this->topSlope->setValue(preset.topSlope);
        this->topStartHeight->setValue(preset.topStart);
        this->rockDatablock->setValue(Ogre::String(preset.rock));
        this->topDatablock->setValue(Ogre::String(preset.top));
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Geometry
    ///////////////////////////////////////////////////////////////////////////////////////////////

    Ogre::Real ProceduralMountainComponent::sampleHeight(Ogre::Real u, Ogre::Real v) const
    {
        const int baseSeed = this->seed->getInt();
        const Ogre::Real sharp = Ogre::Math::Clamp(this->sharpness->getReal(), 0.0f, 1.0f);

        int mainIndex = 0;
        const std::vector<MountainPeak> peakList = mountainPeaks(this->peaks->getInt(), Ogre::Math::Clamp(this->peakSpread->getReal(), 0.0f, 1.0f), baseSeed, mainIndex);

        // ── Peaks: the highest one wins, so they melt into one range ───────────────────────────
        Ogre::Real h = 0.0f;
        Ogre::Real mainDistance = 2.0f;
        for (size_t k = 0; k < peakList.size(); ++k)
        {
            const MountainPeak& peak = peakList[k];
            const Ogre::Real du = (u - peak.centreU) / peak.radiusU;
            const Ogre::Real dv = v / peak.radiusV;
            const Ogre::Real d = std::sqrt(du * du + dv * dv);

            if (static_cast<int>(k) == mainIndex)
            {
                mainDistance = d;
            }

            h = std::max(h, peak.height * mountainPeakShape(d, sharp));
        }

        // ── Crater: inside its rim the main summit is replaced by a flat floor ─────────────────
        const Ogre::Real craterAmount = Ogre::Math::Clamp(this->crater->getReal(), 0.0f, 1.0f);
        Ogre::Real bowl = 0.0f;
        if (craterAmount > 0.0f)
        {
            const Ogre::Real craterRadius = 0.12f + 0.2f * craterAmount;
            if (mainDistance < craterRadius)
            {
                const Ogre::Real rimHeight = mountainPeakShape(craterRadius, sharp);
                const Ogre::Real floorHeight = rimHeight - 0.35f * craterAmount;
                bowl = mountainFade(mainDistance, craterRadius * 0.6f, craterRadius);
                h = std::min(h, rimHeight) + (floorHeight - std::min(h, rimHeight)) * bowl;
            }
        }

        // ── Noise: multiplicative, so the foot stays at zero ──────────────────────────────────
        const Ogre::Real rough = Ogre::Math::Clamp(this->roughness->getReal(), 0.0f, 1.0f);
        if (rough > 0.0f && h > 0.0f)
        {
            const Ogre::Real detail = std::max(0.5f, this->detailSize->getReal());
            const Ogre::Real x = u * this->mountainWidth->getReal() * 0.5f / detail;
            const Ogre::Real z = v * this->mountainDepth->getReal() * 0.5f / detail;

            const Ogre::Real n = mountainFbm(x, z, baseSeed);
            Ogre::Real ridge = 1.0f - std::abs(2.0f * mountainFbm(x * 0.7f, z * 0.7f, baseSeed + 977) - 1.0f);
            ridge = ridge * ridge;

            const Ogre::Real ridgedAmount = Ogre::Math::Clamp(this->ridged->getReal(), 0.0f, 1.0f);
            const Ogre::Real detailNoise = n + (ridge - n) * ridgedAmount;

            // The crater floor stays calm, otherwise it would never be flat enough for the top datablock
            h *= 1.0f + rough * (detailNoise * 2.0f - 1.0f) * 0.6f * (1.0f - 0.85f * bowl);
        }

        // ── Plateau: cut flat and stretched back to full height ───────────────────────────────
        const Ogre::Real plateauAmount = Ogre::Math::Clamp(this->plateau->getReal(), 0.0f, 1.0f);
        if (plateauAmount > 0.0f)
        {
            const Ogre::Real cap = 1.0f - 0.6f * plateauAmount;
            if (h > cap)
            {
                h = cap + (h - cap) * 0.05f;
            }
            h /= cap;
        }

        // ── Terraces: flat steps with short steep risers ──────────────────────────────────────
        const int terraceCount = this->terraces->getInt();
        if (terraceCount > 0)
        {
            const Ogre::Real q = h * static_cast<Ogre::Real>(terraceCount);
            const Ogre::Real step = std::floor(q);
            const Ogre::Real t = Ogre::Math::Clamp((q - step - 0.65f) / 0.35f, 0.0f, 1.0f);
            h = (step + t * t * (3.0f - 2.0f * t)) / static_cast<Ogre::Real>(terraceCount);
        }

        // ── Border: always exactly zero, so the mountain stands on its node's plane ──────────
        h *= mountainFade(std::abs(u), 0.85f, 1.0f) * mountainFade(std::abs(v), 0.85f, 1.0f);

        return std::max(0.0f, h);
    }

    void ProceduralMountainComponent::buildGeometry(void)
    {
        this->partVertices.assign(2, std::vector<float>());
        this->partIndices.assign(2, std::vector<Ogre::uint32>());

        const Ogre::Real width = std::max(1.0f, this->mountainWidth->getReal());
        const Ogre::Real depth = std::max(1.0f, this->mountainDepth->getReal());
        const Ogre::Real mountainHeight = std::max(0.1f, this->height->getReal());

        // v runs from the back (-1) to the camera side (+1): the editor and game camera look along -Z, so the side the player sees is +Z.
        // Front Half Only starts a little behind the ridge.
        const Ogre::Real vStart = (true == this->frontHalfOnly->getBool()) ? -0.3f : -1.0f;

        const int cellsU = Ogre::Math::Clamp(this->resolution->getInt(), 8, 512);
        const int fullCellsV = std::max(4, static_cast<int>(std::round(static_cast<Ogre::Real>(cellsU) * depth / width)));
        const int cellsV = Ogre::Math::Clamp(static_cast<int>(std::round(static_cast<Ogre::Real>(fullCellsV) * (1.0f - vStart) * 0.5f)), 2, 512);

        const int pointsU = cellsU + 1;
        const int pointsV = cellsV + 1;

        const Ogre::Real stepU = 2.0f / static_cast<Ogre::Real>(cellsU);
        const Ogre::Real stepV = (1.0f - vStart) / static_cast<Ogre::Real>(cellsV);

        // ── Heights and positions ───────────────────────────────────────────────────────────
        std::vector<Ogre::Vector3> positions(pointsU * pointsV);
        std::vector<Ogre::Real> heightFraction(pointsU * pointsV);

        for (int j = 0; j < pointsV; ++j)
        {
            const Ogre::Real v = vStart + stepV * static_cast<Ogre::Real>(j);
            for (int i = 0; i < pointsU; ++i)
            {
                const Ogre::Real u = -1.0f + stepU * static_cast<Ogre::Real>(i);
                const Ogre::Real h = this->sampleHeight(u, v);
                const int index = j * pointsU + i;
                heightFraction[index] = h;
                positions[index] = Ogre::Vector3(u * width * 0.5f, h * mountainHeight, v * depth * 0.5f);
            }
        }

        // ── Smooth normals from the height differences ──────────────────────────────────────
        std::vector<Ogre::Vector3> normals(pointsU * pointsV);
        for (int j = 0; j < pointsV; ++j)
        {
            for (int i = 0; i < pointsU; ++i)
            {
                const int i0 = std::max(0, i - 1);
                const int i1 = std::min(pointsU - 1, i + 1);
                const int j0 = std::max(0, j - 1);
                const int j1 = std::min(pointsV - 1, j + 1);

                const Ogre::Vector3 alongX = positions[j * pointsU + i1] - positions[j * pointsU + i0];
                const Ogre::Vector3 alongZ = positions[j1 * pointsU + i] - positions[j0 * pointsU + i];

                // z x x points up for a flat grid
                Ogre::Vector3 normal = alongZ.crossProduct(alongX);
                if (normal.squaredLength() < 1e-12f)
                {
                    normal = Ogre::Vector3::UNIT_Y;
                }
                normal.normalise();
                normals[j * pointsU + i] = normal;
            }
        }

        // ── Triangles, sorted into rock (0) and top (1) ─────────────────────────────────────
        const bool hasTop = false == this->topDatablock->getString().empty();
        const Ogre::Real slopeThreshold = Ogre::Math::Clamp(this->topSlope->getReal(), 0.0f, 1.0f);
        const Ogre::Real startThreshold = Ogre::Math::Clamp(this->topStartHeight->getReal(), 0.0f, 1.0f);
        const Ogre::Real edgeNoise = Ogre::Math::Clamp(this->topEdgeNoise->getReal(), 0.0f, 1.0f);
        const Ogre::Real edgeNoiseSize = std::max(0.5f, this->detailSize->getReal() * 0.4f);
        const int baseSeed = this->seed->getInt();
        const Ogre::Vector2 tiling = this->uvTiling->getVector2();

        // Grid point -> vertex index in each part, -1 = not used there yet
        std::vector<int> remap[2];
        remap[0].assign(pointsU * pointsV, -1);
        remap[1].assign(pointsU * pointsV, -1);
        Ogre::uint32 vertexCount[2] = {0u, 0u};

        auto vertexOf = [&](int part, int gridIndex) -> Ogre::uint32
        {
            if (remap[part][gridIndex] < 0)
            {
                const Ogre::Vector3& p = positions[gridIndex];
                const Ogre::Vector3& n = normals[gridIndex];
                std::vector<float>& verts = this->partVertices[part];
                verts.push_back(p.x);
                verts.push_back(p.y);
                verts.push_back(p.z);
                verts.push_back(n.x);
                verts.push_back(n.y);
                verts.push_back(n.z);
                // Front and top projection at once: v follows y on walls facing the camera and z on flat ground
                verts.push_back(p.x * tiling.x);
                verts.push_back((p.z - p.y) * tiling.y);
                remap[part][gridIndex] = static_cast<int>(vertexCount[part]);
                vertexCount[part]++;
            }
            return static_cast<Ogre::uint32>(remap[part][gridIndex]);
        };

        const bool withGround = this->groundPlane->getBool();

        auto addTriangle = [&](int a, int b, int c)
        {
            // Ground Plane off: a triangle lying completely on the ground (all corners at height 0) is left out
            if (false == withGround && positions[a].y <= 0.0f && positions[b].y <= 0.0f && positions[c].y <= 0.0f)
            {
                return;
            }

            int part = 0;
            if (true == hasTop)
            {
                const Ogre::Vector3 centre = (positions[a] + positions[b] + positions[c]) / 3.0f;
                const Ogre::Real normalY = (normals[a].y + normals[b].y + normals[c].y) / 3.0f;
                const Ogre::Real fraction = (heightFraction[a] + heightFraction[b] + heightFraction[c]) / 3.0f;

                // Shifts both thresholds by the same noise, so the border frays instead of following the grid
                const Ogre::Real jitter = (mountainFbm(centre.x / edgeNoiseSize, centre.z / edgeNoiseSize, baseSeed + 4111) - 0.5f) * 2.0f * edgeNoise;

                if (normalY >= slopeThreshold + jitter * 0.15f && fraction >= startThreshold + jitter * 0.1f)
                {
                    part = 1;
                }
            }

            this->partIndices[part].push_back(vertexOf(part, a));
            this->partIndices[part].push_back(vertexOf(part, b));
            this->partIndices[part].push_back(vertexOf(part, c));
        };

        for (int j = 0; j < cellsV; ++j)
        {
            for (int i = 0; i < cellsU; ++i)
            {
                const int a = j * pointsU + i;
                const int b = j * pointsU + i + 1;
                const int c = (j + 1) * pointsU + i + 1;
                const int d = (j + 1) * pointsU + i;

                // Counter clockwise seen from above
                addTriangle(a, d, c);
                addTriangle(a, c, b);
            }
        }

        // ── Closing: walls along open borders and a bottom plate, all rock ──────────────────
        // Vertices of the walls and the plate get their own flat normals, so the hard edge stays sharp.
        std::vector<float>& rockVertices = this->partVertices[0];
        std::vector<Ogre::uint32>& rockIndices = this->partIndices[0];

        auto addFlatVertex = [&](const Ogre::Vector3& p, const Ogre::Vector3& n) -> Ogre::uint32
        {
            rockVertices.push_back(p.x);
            rockVertices.push_back(p.y);
            rockVertices.push_back(p.z);
            rockVertices.push_back(n.x);
            rockVertices.push_back(n.y);
            rockVertices.push_back(n.z);
            // Walls along X are mapped with z instead of x, so they do not get a single stretched texel column
            rockVertices.push_back((std::abs(n.x) > 0.5f ? p.z : p.x) * tiling.x);
            rockVertices.push_back((p.z - p.y) * tiling.y);
            return vertexCount[0]++;
        };

        auto addFlatTriangle = [&](const Ogre::Vector3& p0, const Ogre::Vector3& p1, const Ogre::Vector3& p2, const Ogre::Vector3& outward)
        {
            // Counter clockwise seen from outside
            const bool flip = (p1 - p0).crossProduct(p2 - p0).dotProduct(outward) < 0.0f;
            const Ogre::uint32 i0 = addFlatVertex(p0, outward);
            const Ogre::uint32 i1 = addFlatVertex(flip ? p2 : p1, outward);
            const Ogre::uint32 i2 = addFlatVertex(flip ? p1 : p2, outward);
            rockIndices.push_back(i0);
            rockIndices.push_back(i1);
            rockIndices.push_back(i2);
        };

        // Wall from the surface edge between two border grid points down to y = 0. Only where the surface is above the ground,
        // i.e. at the cut of Front Half Only - the faded borders lie on the ground and need none.
        auto addWall = [&](int gridA, int gridB, const Ogre::Vector3& outward)
        {
            const Ogre::Vector3& topA = positions[gridA];
            const Ogre::Vector3& topB = positions[gridB];
            if (topA.y <= 0.0f && topB.y <= 0.0f)
            {
                return;
            }
            const Ogre::Vector3 bottomA(topA.x, 0.0f, topA.z);
            const Ogre::Vector3 bottomB(topB.x, 0.0f, topB.z);
            if (topA.y > 0.0f)
            {
                addFlatTriangle(bottomA, topA, topB, outward);
            }
            if (topB.y > 0.0f)
            {
                addFlatTriangle(bottomA, topB, bottomB, outward);
            }
        };

        for (int i = 0; i < cellsU; ++i)
        {
            addWall(i, i + 1, Ogre::Vector3::NEGATIVE_UNIT_Z);
            addWall(cellsV * pointsU + i, cellsV * pointsU + i + 1, Ogre::Vector3::UNIT_Z);
        }
        for (int j = 0; j < cellsV; ++j)
        {
            addWall(j * pointsU, (j + 1) * pointsU, Ogre::Vector3::NEGATIVE_UNIT_X);
            addWall(j * pointsU + cellsU, (j + 1) * pointsU + cellsU, Ogre::Vector3::UNIT_X);
        }

        // Bottom plate over the whole footprint, facing down. It uses the same border points as the surface and the walls,
        // so there are no T-junctions (which would flicker as pixel cracks): one strip per column, the outer two columns per cell.
        auto groundPoint = [&](int i, int j) -> Ogre::Vector3
        {
            const Ogre::Vector3& p = positions[j * pointsU + i];
            return Ogre::Vector3(p.x, 0.0f, p.z);
        };

        // Ground Plane off: only under the cells that are raised, so the bottom does not stick out flat around the mountain either
        if (false == withGround)
        {
            for (int j = 0; j < cellsV; ++j)
            {
                for (int i = 0; i < cellsU; ++i)
                {
                    const bool raised = positions[j * pointsU + i].y > 0.0f || positions[j * pointsU + i + 1].y > 0.0f || positions[(j + 1) * pointsU + i].y > 0.0f || positions[(j + 1) * pointsU + i + 1].y > 0.0f;
                    if (true == raised)
                    {
                        addFlatTriangle(groundPoint(i, j), groundPoint(i + 1, j), groundPoint(i + 1, j + 1), Ogre::Vector3::NEGATIVE_UNIT_Y);
                        addFlatTriangle(groundPoint(i, j), groundPoint(i + 1, j + 1), groundPoint(i, j + 1), Ogre::Vector3::NEGATIVE_UNIT_Y);
                    }
                }
            }
            return;
        }

        for (int i = 0; i < cellsU; ++i)
        {
            const bool outerColumn = (0 == i || cellsU - 1 == i);
            const int rows = (true == outerColumn) ? cellsV : 1;
            for (int r = 0; r < rows; ++r)
            {
                const int j0 = (true == outerColumn) ? r : 0;
                const int j1 = (true == outerColumn) ? r + 1 : cellsV;
                addFlatTriangle(groundPoint(i, j0), groundPoint(i + 1, j0), groundPoint(i + 1, j1), Ogre::Vector3::NEGATIVE_UNIT_Y);
                addFlatTriangle(groundPoint(i, j0), groundPoint(i + 1, j1), groundPoint(i, j1), Ogre::Vector3::NEGATIVE_UNIT_Y);
            }
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Mesh
    ///////////////////////////////////////////////////////////////////////////////////////////////

    void ProceduralMountainComponent::regenerate(void)
    {
        this->destroyMountainMesh();

        if (false == this->activated->getBool())
        {
            return;
        }

        this->buildGeometry();

        this->createMountainMesh();
    }

    void ProceduralMountainComponent::createMountainMesh(void)
    {
        if (true == this->partIndices[0].empty() && true == this->partIndices[1].empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralMountainComponent] Nothing to build - the mountain has no height");
            return;
        }

        const std::vector<std::vector<float>> partVerts = this->partVertices;
        const std::vector<std::vector<Ogre::uint32>> partInds = this->partIndices;

        GraphicsModule::RenderCommand renderCommand = [this, partVerts, partInds]()
        {
            this->createMountainMeshInternal(partVerts, partInds);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralMountainComponent::createMountainMesh");

        this->partVertices.clear();
        this->partIndices.clear();

        // Walkable mountain: a PhysicsArtifactComponent (Collision Type Tree, Serialize false) on the same game object
        // rebuilds its collision from the new item, like ProceduralBlockComponent::updatePhysicsCollision.
        // Without a body yet (artifact postInit after this one) reCreateCollision does nothing, its postInit then uses the item.
        if (nullptr != this->mountainItem)
        {
            const auto& physicsArtifactCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsArtifactComponent>());
            if (nullptr != physicsArtifactCompPtr)
            {
                physicsArtifactCompPtr->reCreateCollision();
            }
        }
    }

    void ProceduralMountainComponent::createMountainMeshInternal(const std::vector<std::vector<float>>& partVerts, const std::vector<std::vector<Ogre::uint32>>& partInds)
    {
        Ogre::Root* root = Ogre::Root::getSingletonPtr();
        Ogre::RenderSystem* renderSystem = root->getRenderSystem();
        Ogre::VaoManager* vaoManager = renderSystem->getVaoManager();

        const Ogre::String meshName = this->gameObjectPtr->getName() + "_Mountain_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        const Ogre::String groupName = Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME;

        {
            Ogre::MeshManager& meshMgr = Ogre::MeshManager::getSingleton();
            Ogre::MeshPtr existing = meshMgr.getByName(meshName, groupName);
            if (false == existing.isNull())
            {
                meshMgr.remove(existing->getHandle());
            }
        }

        this->mountainMesh = Ogre::MeshManager::getSingleton().createManual(meshName, groupName, &NOWA::gDummyMeshLoader);
        this->subMeshParts.clear();

        Ogre::VertexElement2Vec vertexElements;
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

        const size_t srcFloatsPerVertex = 8;
        const size_t dstFloatsPerVertex = 12;

        Ogre::Vector3 minBounds(std::numeric_limits<float>::max());
        Ogre::Vector3 maxBounds(std::numeric_limits<float>::lowest());

        // An empty part gets NO submesh: a zero sized buffer crashes whatever walks the submeshes later.
        for (size_t part = 0; part < partVerts.size(); ++part)
        {
            const size_t numVerts = partVerts[part].size() / srcFloatsPerVertex;
            if (0 == numVerts || true == partInds[part].empty())
            {
                continue;
            }

            Ogre::SubMesh* subMesh = this->mountainMesh->createSubMesh();
            this->subMeshParts.push_back(static_cast<int>(part));

            const size_t vertexDataSize = numVerts * dstFloatsPerVertex * sizeof(float);
            float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(vertexDataSize, Ogre::MEMCATEGORY_GEOMETRY));

            for (size_t i = 0; i < numVerts; ++i)
            {
                const size_t srcOffset = i * srcFloatsPerVertex;
                const size_t dstOffset = i * dstFloatsPerVertex;

                const Ogre::Vector3 pos(partVerts[part][srcOffset + 0], partVerts[part][srcOffset + 1], partVerts[part][srcOffset + 2]);
                minBounds.makeFloor(pos);
                maxBounds.makeCeil(pos);

                vertexData[dstOffset + 0] = pos.x;
                vertexData[dstOffset + 1] = pos.y;
                vertexData[dstOffset + 2] = pos.z;

                const Ogre::Vector3 normal(partVerts[part][srcOffset + 3], partVerts[part][srcOffset + 4], partVerts[part][srcOffset + 5]);
                vertexData[dstOffset + 3] = normal.x;
                vertexData[dstOffset + 4] = normal.y;
                vertexData[dstOffset + 5] = normal.z;

                // Tangent along +u (= +x), made perpendicular to the normal
                Ogre::Vector3 tangent = Ogre::Vector3::UNIT_X - normal * normal.dotProduct(Ogre::Vector3::UNIT_X);
                if (tangent.squaredLength() < 1e-8f)
                {
                    tangent = normal.crossProduct(Ogre::Vector3::UNIT_Z);
                }
                tangent.normalise();

                vertexData[dstOffset + 6] = tangent.x;
                vertexData[dstOffset + 7] = tangent.y;
                vertexData[dstOffset + 8] = tangent.z;
                vertexData[dstOffset + 9] = 1.0f;

                vertexData[dstOffset + 10] = partVerts[part][srcOffset + 6];
                vertexData[dstOffset + 11] = partVerts[part][srcOffset + 7];
            }

            Ogre::VertexBufferPacked* vertexBuffer = nullptr;
            try
            {
                vertexBuffer = vaoManager->createVertexBuffer(vertexElements, numVerts, Ogre::BT_IMMUTABLE, vertexData, true);
            }
            catch (Ogre::Exception& e)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralMountainComponent] Vertex buffer creation failed: " + e.getDescription());
                return;
            }

            const size_t indexDataSize = partInds[part].size() * sizeof(Ogre::uint32);
            Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(indexDataSize, Ogre::MEMCATEGORY_GEOMETRY));
            memcpy(indexData, partInds[part].data(), indexDataSize);

            Ogre::IndexBufferPacked* indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, partInds[part].size(), Ogre::BT_IMMUTABLE, indexData, true);

            Ogre::VertexBufferPackedVec vertexBuffers;
            vertexBuffers.push_back(vertexBuffer);

            Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

            subMesh->mVao[Ogre::VpNormal].push_back(vao);
            subMesh->mVao[Ogre::VpShadow].push_back(vao);
        }

        if (0 == this->mountainMesh->getNumSubMeshes())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralMountainComponent] No submesh had geometry");
            return;
        }

        Ogre::Aabb bounds;
        bounds.setExtents(minBounds, maxBounds);
        this->mountainMesh->_setBounds(bounds, false);
        this->mountainMesh->_setBoundingSphereRadius(bounds.getRadius());

        this->mountainItem = this->gameObjectPtr->getSceneManager()->createItem(this->mountainMesh, (true == this->gameObjectPtr->getSceneNode()->isStatic()) ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC);

        this->applyDatablocks();

        this->gameObjectPtr->getSceneNode()->attachObject(this->mountainItem);
        this->mountainItem->setCastShadows(this->gameObjectPtr->getCastShadows());
        this->gameObjectPtr->setDoNotDestroyMovableObject(true);
        this->gameObjectPtr->init(this->mountainItem);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralMountainComponent] Mountain built: " + Ogre::StringConverter::toString(this->mountainMesh->getNumSubMeshes()) + " submeshes");
    }

    void ProceduralMountainComponent::applyDatablocks(void)
    {
        if (nullptr == this->mountainItem)
        {
            return;
        }

        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();

        const Ogre::Real brightnessValue = this->brightness->getReal();
        // At full brightness the sources are used directly, no clone needed
        const bool needsClone = std::abs(brightnessValue - 1.0f) > 0.001f;

        const size_t numSubItems = std::min(this->mountainItem->getNumSubItems(), this->subMeshParts.size());

        this->clonedDatablockNames.resize(numSubItems);
        this->clonedSourceNames.resize(numSubItems);

        for (size_t i = 0; i < numSubItems; ++i)
        {
            const Ogre::String sourceName = (0 == this->subMeshParts[i]) ? this->rockDatablock->getString() : this->topDatablock->getString();
            Ogre::HlmsDatablock* source = (false == sourceName.empty()) ? hlmsManager->getDatablockNoDefault(sourceName) : nullptr;

            if (nullptr == source)
            {
                if (false == sourceName.empty())
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[ProceduralMountainComponent] Datablock '" + sourceName + "' not found - keeping the default material");
                }
                continue;
            }

            const Ogre::String cloneName = "ProceduralMountain_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_s" + Ogre::StringConverter::toString(static_cast<unsigned int>(i));

            Ogre::HlmsPbsDatablock* sourcePbs = dynamic_cast<Ogre::HlmsPbsDatablock*>(source);

            // Point the subitem at the source first, so an old clone can be destroyed safely
            this->mountainItem->getSubItem(i)->setDatablock(source);

            // A clone of another source carries the wrong textures, and without a clone need it has to go anyway
            if (false == this->clonedDatablockNames[i].empty() && (false == needsClone || this->clonedSourceNames[i] != sourceName || nullptr == sourcePbs))
            {
                Ogre::HlmsDatablock* oldClone = hlmsManager->getDatablockNoDefault(this->clonedDatablockNames[i]);
                if (nullptr != oldClone && nullptr != oldClone->getCreator())
                {
                    oldClone->getCreator()->destroyDatablock(this->clonedDatablockNames[i]);
                }
                this->clonedDatablockNames[i].clear();
                this->clonedSourceNames[i].clear();
            }

            if (false == needsClone)
            {
                continue;
            }

            if (nullptr == sourcePbs)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[ProceduralMountainComponent] Datablock '" + sourceName + "' is not a PBS datablock - Brightness cannot be applied");
                continue;
            }

            Ogre::HlmsPbsDatablock* clonePbs = dynamic_cast<Ogre::HlmsPbsDatablock*>(hlmsManager->getDatablockNoDefault(cloneName));
            if (nullptr == clonePbs)
            {
                try
                {
                    clonePbs = dynamic_cast<Ogre::HlmsPbsDatablock*>(sourcePbs->clone(cloneName));
                }
                catch (Ogre::Exception& e)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralMountainComponent] Could not clone datablock: " + e.getDescription());
                    continue;
                }
            }

            if (nullptr == clonePbs)
            {
                continue;
            }

            // Always scaled off the source, reading the clone back would compound the factor
            clonePbs->setDiffuse(sourcePbs->getDiffuse() * brightnessValue);
            this->mountainItem->getSubItem(i)->setDatablock(clonePbs);

            this->clonedDatablockNames[i] = cloneName;
            this->clonedSourceNames[i] = sourceName;
        }
    }

    void ProceduralMountainComponent::destroyClonedDatablocks(void)
    {
        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();

        for (size_t i = 0; i < this->clonedDatablockNames.size(); ++i)
        {
            const Ogre::String& cloneName = this->clonedDatablockNames[i];
            if (true == cloneName.empty())
            {
                continue;
            }

            // Point the subitem somewhere else FIRST: destroying a datablock an Item still references is a crash
            if (nullptr != this->mountainItem && i < this->mountainItem->getNumSubItems())
            {
                Ogre::HlmsDatablock* source = hlmsManager->getDatablockNoDefault(this->clonedSourceNames[i]);
                this->mountainItem->getSubItem(i)->setDatablock(nullptr != source ? source : hlmsManager->getDefaultDatablock());
            }

            Ogre::HlmsDatablock* clone = hlmsManager->getDatablockNoDefault(cloneName);
            if (nullptr != clone && nullptr != clone->getCreator())
            {
                try
                {
                    clone->getCreator()->destroyDatablock(cloneName);
                }
                catch (Ogre::Exception& e)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralMountainComponent] Could not destroy cloned datablock: " + e.getDescription());
                }
            }
        }

        this->clonedDatablockNames.clear();
        this->clonedSourceNames.clear();
    }

    void ProceduralMountainComponent::destroyMountainMesh(void)
    {
        if (nullptr == this->mountainItem && nullptr == this->mountainMesh && true == this->clonedDatablockNames.empty())
        {
            return;
        }

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            // Clones first, while the Item still exists to be pointed away from them
            this->destroyClonedDatablocks();

            if (nullptr != this->mountainItem)
            {
                if (this->mountainItem->getParentSceneNode())
                {
                    this->mountainItem->getParentSceneNode()->detachObject(this->mountainItem);
                }
                this->gameObjectPtr->getSceneManager()->destroyItem(this->mountainItem);
                this->mountainItem = nullptr;
                this->gameObjectPtr->nullMovableObject();
            }

            if (this->mountainMesh)
            {
                Ogre::MeshManager::getSingleton().remove(this->mountainMesh->getHandle());
                this->mountainMesh.reset();
            }

            this->subMeshParts.clear();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralMountainComponent::destroyMountainMesh");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Attribute access
    ///////////////////////////////////////////////////////////////////////////////////////////////

    void ProceduralMountainComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
        this->regenerate();
    }

    bool ProceduralMountainComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void ProceduralMountainComponent::setStyle(const Ogre::String& style)
    {
        this->style->setListSelectedValue(style);
        this->applyStylePreset(style);
        this->regenerate();

        // The preset changed several other attributes, the properties panel has to show them
        boost::shared_ptr<EventDataRefreshGui> eventDataRefreshGui(new EventDataRefreshGui());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshGui);
    }

    Ogre::String ProceduralMountainComponent::getStyle(void) const
    {
        return this->style->getListSelectedValue();
    }

    void ProceduralMountainComponent::setMountainWidth(Ogre::Real width)
    {
        this->mountainWidth->setValue(Ogre::Math::Clamp(width, 1.0f, 5000.0f));
        this->regenerate();
    }

    Ogre::Real ProceduralMountainComponent::getMountainWidth(void) const
    {
        return this->mountainWidth->getReal();
    }

    void ProceduralMountainComponent::setMountainDepth(Ogre::Real depth)
    {
        this->mountainDepth->setValue(Ogre::Math::Clamp(depth, 1.0f, 5000.0f));
        this->regenerate();
    }

    Ogre::Real ProceduralMountainComponent::getMountainDepth(void) const
    {
        return this->mountainDepth->getReal();
    }

    void ProceduralMountainComponent::setHeight(Ogre::Real height)
    {
        this->height->setValue(Ogre::Math::Clamp(height, 0.1f, 2000.0f));
        this->regenerate();
    }

    Ogre::Real ProceduralMountainComponent::getHeight(void) const
    {
        return this->height->getReal();
    }

    void ProceduralMountainComponent::setPeaks(int peaks)
    {
        this->peaks->setValue(Ogre::Math::Clamp(peaks, 1, 16));
        this->regenerate();
    }

    int ProceduralMountainComponent::getPeaks(void) const
    {
        return this->peaks->getInt();
    }

    void ProceduralMountainComponent::setPeakSpread(Ogre::Real spread)
    {
        this->peakSpread->setValue(Ogre::Math::Clamp(spread, 0.0f, 1.0f));
        this->regenerate();
    }

    Ogre::Real ProceduralMountainComponent::getPeakSpread(void) const
    {
        return this->peakSpread->getReal();
    }

    void ProceduralMountainComponent::setSharpness(Ogre::Real sharpness)
    {
        this->sharpness->setValue(Ogre::Math::Clamp(sharpness, 0.0f, 1.0f));
        this->regenerate();
    }

    Ogre::Real ProceduralMountainComponent::getSharpness(void) const
    {
        return this->sharpness->getReal();
    }

    void ProceduralMountainComponent::setRoughness(Ogre::Real roughness)
    {
        this->roughness->setValue(Ogre::Math::Clamp(roughness, 0.0f, 1.0f));
        this->regenerate();
    }

    Ogre::Real ProceduralMountainComponent::getRoughness(void) const
    {
        return this->roughness->getReal();
    }

    void ProceduralMountainComponent::setDetailSize(Ogre::Real detailSize)
    {
        this->detailSize->setValue(Ogre::Math::Clamp(detailSize, 0.5f, 1000.0f));
        this->regenerate();
    }

    Ogre::Real ProceduralMountainComponent::getDetailSize(void) const
    {
        return this->detailSize->getReal();
    }

    void ProceduralMountainComponent::setRidged(Ogre::Real ridged)
    {
        this->ridged->setValue(Ogre::Math::Clamp(ridged, 0.0f, 1.0f));
        this->regenerate();
    }

    Ogre::Real ProceduralMountainComponent::getRidged(void) const
    {
        return this->ridged->getReal();
    }

    void ProceduralMountainComponent::setTerraces(int terraces)
    {
        this->terraces->setValue(Ogre::Math::Clamp(terraces, 0, 32));
        this->regenerate();
    }

    int ProceduralMountainComponent::getTerraces(void) const
    {
        return this->terraces->getInt();
    }

    void ProceduralMountainComponent::setPlateau(Ogre::Real plateau)
    {
        this->plateau->setValue(Ogre::Math::Clamp(plateau, 0.0f, 1.0f));
        this->regenerate();
    }

    Ogre::Real ProceduralMountainComponent::getPlateau(void) const
    {
        return this->plateau->getReal();
    }

    void ProceduralMountainComponent::setCrater(Ogre::Real crater)
    {
        this->crater->setValue(Ogre::Math::Clamp(crater, 0.0f, 1.0f));
        this->regenerate();
    }

    Ogre::Real ProceduralMountainComponent::getCrater(void) const
    {
        return this->crater->getReal();
    }

    void ProceduralMountainComponent::setResolution(int resolution)
    {
        this->resolution->setValue(Ogre::Math::Clamp(resolution, 8, 512));
        this->regenerate();
    }

    int ProceduralMountainComponent::getResolution(void) const
    {
        return this->resolution->getInt();
    }

    void ProceduralMountainComponent::setFrontHalfOnly(bool frontHalfOnly)
    {
        this->frontHalfOnly->setValue(frontHalfOnly);
        this->regenerate();
    }

    bool ProceduralMountainComponent::getFrontHalfOnly(void) const
    {
        return this->frontHalfOnly->getBool();
    }

    void ProceduralMountainComponent::setSeed(int seed)
    {
        this->seed->setValue(seed);
        this->regenerate();
    }

    int ProceduralMountainComponent::getSeed(void) const
    {
        return this->seed->getInt();
    }

    void ProceduralMountainComponent::setRockDatablock(const Ogre::String& datablockName)
    {
        this->rockDatablock->setValue(datablockName);

        // Material only, the geometry does not change
        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->applyDatablocks();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralMountainComponent::setRockDatablock");
    }

    Ogre::String ProceduralMountainComponent::getRockDatablock(void) const
    {
        return this->rockDatablock->getString();
    }

    void ProceduralMountainComponent::setTopDatablock(const Ogre::String& datablockName)
    {
        // Rebuild: an empty top datablock puts every triangle into the rock submesh and back
        this->topDatablock->setValue(datablockName);
        this->regenerate();
    }

    Ogre::String ProceduralMountainComponent::getTopDatablock(void) const
    {
        return this->topDatablock->getString();
    }

    void ProceduralMountainComponent::setTopSlope(Ogre::Real topSlope)
    {
        this->topSlope->setValue(Ogre::Math::Clamp(topSlope, 0.0f, 1.0f));
        this->regenerate();
    }

    Ogre::Real ProceduralMountainComponent::getTopSlope(void) const
    {
        return this->topSlope->getReal();
    }

    void ProceduralMountainComponent::setTopStartHeight(Ogre::Real topStartHeight)
    {
        this->topStartHeight->setValue(Ogre::Math::Clamp(topStartHeight, 0.0f, 1.0f));
        this->regenerate();
    }

    Ogre::Real ProceduralMountainComponent::getTopStartHeight(void) const
    {
        return this->topStartHeight->getReal();
    }

    void ProceduralMountainComponent::setTopEdgeNoise(Ogre::Real topEdgeNoise)
    {
        this->topEdgeNoise->setValue(Ogre::Math::Clamp(topEdgeNoise, 0.0f, 1.0f));
        this->regenerate();
    }

    Ogre::Real ProceduralMountainComponent::getTopEdgeNoise(void) const
    {
        return this->topEdgeNoise->getReal();
    }

    void ProceduralMountainComponent::setBrightness(Ogre::Real brightness)
    {
        this->brightness->setValue(Ogre::Math::Clamp(brightness, 0.0f, 4.0f));

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->applyDatablocks();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralMountainComponent::setBrightness");
    }

    Ogre::Real ProceduralMountainComponent::getBrightness(void) const
    {
        return this->brightness->getReal();
    }

    void ProceduralMountainComponent::setUVTiling(const Ogre::Vector2& tiling)
    {
        this->uvTiling->setValue(tiling);
        this->regenerate();
    }

    Ogre::Vector2 ProceduralMountainComponent::getUVTiling(void) const
    {
        return this->uvTiling->getVector2();
    }

    void ProceduralMountainComponent::setGroundPlane(bool groundPlane)
    {
        this->groundPlane->setValue(groundPlane);
        this->regenerate();
    }

    bool ProceduralMountainComponent::getGroundPlane(void) const
    {
        return this->groundPlane->getBool();
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    //  Lua API
    ///////////////////////////////////////////////////////////////////////////////////////////////

    ProceduralMountainComponent* getProceduralMountainComponent(GameObject* go)
    {
        return NOWA::makeStrongPtr(go->getComponent<ProceduralMountainComponent>()).get();
    }

    ProceduralMountainComponent* getProceduralMountainComponentFromName(GameObject* go, const Ogre::String& name)
    {
        return NOWA::makeStrongPtr(go->getComponentFromName<ProceduralMountainComponent>(name)).get();
    }

    void ProceduralMountainComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<ProceduralMountainComponent, GameObjectComponent>("ProceduralMountainComponent")
                .def("setActivated", &ProceduralMountainComponent::setActivated)
                .def("isActivated", &ProceduralMountainComponent::isActivated)
                .def("setStyle", &ProceduralMountainComponent::setStyle)
                .def("getStyle", &ProceduralMountainComponent::getStyle)
                .def("setMountainWidth", &ProceduralMountainComponent::setMountainWidth)
                .def("getMountainWidth", &ProceduralMountainComponent::getMountainWidth)
                .def("setMountainDepth", &ProceduralMountainComponent::setMountainDepth)
                .def("getMountainDepth", &ProceduralMountainComponent::getMountainDepth)
                .def("setHeight", &ProceduralMountainComponent::setHeight)
                .def("getHeight", &ProceduralMountainComponent::getHeight)
                .def("setPeaks", &ProceduralMountainComponent::setPeaks)
                .def("getPeaks", &ProceduralMountainComponent::getPeaks)
                .def("setSharpness", &ProceduralMountainComponent::setSharpness)
                .def("getSharpness", &ProceduralMountainComponent::getSharpness)
                .def("setRoughness", &ProceduralMountainComponent::setRoughness)
                .def("getRoughness", &ProceduralMountainComponent::getRoughness)
                .def("setSeed", &ProceduralMountainComponent::setSeed)
                .def("getSeed", &ProceduralMountainComponent::getSeed)
                .def("setRockDatablock", &ProceduralMountainComponent::setRockDatablock)
                .def("getRockDatablock", &ProceduralMountainComponent::getRockDatablock)
                .def("setTopDatablock", &ProceduralMountainComponent::setTopDatablock)
                .def("getTopDatablock", &ProceduralMountainComponent::getTopDatablock)
                .def("setBrightness", &ProceduralMountainComponent::setBrightness)
                .def("getBrightness", &ProceduralMountainComponent::getBrightness)
                .def("regenerate", &ProceduralMountainComponent::regenerate)];

        LuaScriptApi::getInstance()->addClassToCollection("ProceduralMountainComponent", "class inherits GameObjectComponent", ProceduralMountainComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralMountainComponent", "void setActivated(bool activated)", "Activates or deactivates the mountain. Deactivating destroys its geometry.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralMountainComponent", "void setStyle(string style)",
            "Applies a style preset and rebuilds: 'Rocky Mountain', 'Grass Hill', 'Snow Peak', 'Desert Mesa', 'Volcano', 'Jungle Hill' or 'Custom'.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralMountainComponent", "void setHeight(float height)", "Height of the highest peak in meters. Rebuilds.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralMountainComponent", "void setSeed(int seed)", "Sets the layout seed and rebuilds. The same seed always gives the same mountain.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralMountainComponent", "void setBrightness(float brightness)", "Diffuse multiplier for both datablocks. Material only, no rebuild.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralMountainComponent", "void regenerate()", "Rebuilds the mountain. Only needed to collapse several changes into one rebuild.");

        gameObjectClass.def("getProceduralMountainComponent", (ProceduralMountainComponent * (*)(GameObject*)) & getProceduralMountainComponent);
        gameObjectClass.def("getProceduralMountainComponentFromName", &getProceduralMountainComponentFromName);
        gameObjectControllerClass.def("castProceduralMountainComponent", &GameObjectController::cast<ProceduralMountainComponent>);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ProceduralMountainComponent getProceduralMountainComponent()", "Gets the ProceduralMountainComponent from this GameObject.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ProceduralMountainComponent getProceduralMountainComponentFromName(string name)", "Gets a named ProceduralMountainComponent from this GameObject.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "ProceduralMountainComponent castProceduralMountainComponent(ProceduralMountainComponent other)", "Casts for Lua auto-completion support.");
    }

} // namespace NOWA
