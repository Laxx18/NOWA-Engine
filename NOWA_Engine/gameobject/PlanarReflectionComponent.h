#ifndef PLANAR_REFLECTION_COMPONENT_H
#define PLANAR_REFLECTION_COMPONENT_H

#include "OgrePlanarReflections.h"
#include "PlaneComponent.h"

#include <atomic>

namespace Ogre
{
    class CompositorWorkspace;
    class TextureGpu;
    class HlmsDatablock;
}

namespace NOWA
{
    class MirrorWorkspaceListener;

    /**
     * @brief	A mirror. Works on its own, without the Ogre::PlanarReflections of the workspace:
     *			- A mirror camera follows the active camera each frame and is reflected at the mirror plane (Camera::enableReflection).
     *			  Hlms clips everything behind the mirror itself (hlms_global_clip_planes for reflected cameras).
     *			- An own workspace renders the scene with that camera into an own texture, before the main workspace renders.
     *			- Without datablock name: the mirror plane gets an own unlit datablock, which samples that texture in screen space
     *			  (planar reflection mode of HlmsUnlit). That is the perfect mirror of the Ogre sample.
     *			- With a datablock name (pbs, e.g. NOWAGlassRoughness2): a copy of that datablock is used, the reflection is its emissive map.
     *			  The mirror camera then looks exactly through the mirror rectangle (off axis frustum), so the texture fits the uv of the plane
     *			  and the lighting, roughness etc. of the datablock lie on top of the reflection.
     */
    class EXPORTED PlanarReflectionComponent : public GameObjectComponent
    {
    public:
        friend class WorkspaceBaseComponent;
        friend class MirrorWorkspaceListener;

        typedef boost::shared_ptr<NOWA::PlanarReflectionComponent> PlanarReflectionCompPtr;

    public:
        PlanarReflectionComponent();

        virtual ~PlanarReflectionComponent();

        /**
         * @see		GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see		GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         *	 @see		GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        /**
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void) override;

        /**
         * @see		GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         *	 @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("PlanarReflectionComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "PlanarReflectionComponent";
        }

        /**
         * @see  GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
        {
        }

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: This component is used to create a mirror. The mirror reflects what is in front of it (the side the plane faces). "
                   "It is only rendered while the active camera is closer than the render distance of the game object. "
                   "Without datablock name a perfect unlit mirror is used. With a pbs datablock name (e.g. NOWAGlassRoughness2) the reflection lies under that material.";
        }

        static std::optional<NOWA::GameObjectTypeDescriptor> getStaticTypeDescriptor()
        {
            NOWA::GameObjectTypeDescriptor desc;
            desc.type = NOWA::MIRROR;
            desc.displayName = "Mirror";
            desc.meshToDisplay = "";
            desc.needsMeshItem = true;
            desc.autoComponents = {PlanarReflectionComponent::getStaticClassName()};
            return desc;
        }

        /**
         * @see		GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         *	 @see		GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        void setUseAccurateLighting(bool accurateLighting);

        bool getUseAccurateLighting(void) const;

        void setImageSize(const Ogre::Vector2& imageSize);

        Ogre::Vector2 getImageSize(void) const;

        void setMirrorSize(const Ogre::Vector2& mirrorSize);

        Ogre::Vector2 getMirrorSize(void) const;

        void setDatablockName(const Ogre::String& datablockName);

        Ogre::String getDatablockName(void) const;

        void setBackgroundColor(const Ogre::Vector3& backgroundColor);

        Ogre::Vector3 getBackgroundColor(void) const;

        /**
         * @brief	Creates the mirror (camera, texture, workspace, datablock) again. Called by the workspace each time it has been (re)created,
         *			e.g. after a camera switch or when HDR has been switched (the texture format follows HDR).
         */
        void connectToPlanarReflections(void);

        /**
         * @brief	Nothing to do any more: the mirror does not use the planar reflections of the workspace. Kept for the workspace, which calls it.
         */
        void disconnectFromPlanarReflections(Ogre::PlanarReflections* planarReflections);

    public:
        static const Ogre::String AttrAccurateLighting(void)
        {
            return "Accurate Lighting:";
        }
        static const Ogre::String AttrImageSize(void)
        {
            return "Image Size:";
        }
        static const Ogre::String AttrMirrorSize(void)
        {
            return "Mirror Size:";
        }
        static const Ogre::String AttrDatablockName(void)
        {
            return "Datablock Name:";
        }
        static const Ogre::String AttrBackgroundColor(void)
        {
            return "Background Color:";
        }

    private:
        void createPlane(void);

        void createMirror(void);

        void destroyMirror(void);

        // Render thread only, see MirrorWorkspaceListener
        void onMirrorPreUpdate(void);

        void onMirrorPosUpdate(void);

        // Render thread only: the mirror camera looks through the mirror rectangle, see header description
        void updatePbsMirrorCamera(Ogre::Camera* camera);

    private:
        Variant* useAccurateLighting;
        Variant* imageSize;
        Variant* mirrorSize;
        Variant* datablockName;
        Variant* backgroundColor;
        bool planarReflectionMeshCreated;
        Ogre::Item* mirrorPlaneItem;

        Ogre::Camera* mirrorCamera;
        Ogre::TextureGpu* mirrorTexture;
        Ogre::CompositorWorkspace* mirrorWorkspace;
        MirrorWorkspaceListener* mirrorWorkspaceListener;
        Ogre::HlmsDatablock* mirrorDatablock;
        // True when the mirror uses a copy of the pbs datablock (datablock name), false for the unlit screen space mirror
        bool usePbsMirror;
        Ogre::String mirrorNodeName;
        Ogre::String mirrorWorkspaceName;
        Ogre::String mirrorDatablockName;
        // The camera the mirror follows. Set on the logic thread, read on the render thread.
        std::atomic<Ogre::Camera*> sourceCamera;
        bool mirrorEnabled;
        // Render thread only: visibility of the mirror plane before it was hidden for its own reflection
        bool wasPlaneVisible;
    };

}; // namespace end

#endif
