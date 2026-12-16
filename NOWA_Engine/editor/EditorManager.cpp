#include "NOWAPrecompiled.h"
#include "EditorManager.h"

#include "gameobject/CameraComponent.h"
#include "gameobject/DatablockPbsComponent.h"
#include "gameobject/DatablockTerraComponent.h"
#include "gameobject/DecalComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/JointComponents.h"
#include "gameobject/LightAreaComponent.h"
#include "gameobject/LightDirectionalComponent.h"
#include "gameobject/LightPointComponent.h"
#include "gameobject/LightSpotComponent.h"
#include "gameobject/LinesComponent.h"
#include "gameobject/ManualObjectComponent.h"
#include "gameobject/MeshEditComponentBase.h"
#include "gameobject/NavMeshComponent.h"
#include "gameobject/NodeComponent.h"
#include "gameobject/OceanComponent.h"
#include "gameobject/PhysicsActiveComponent.h"
#include "gameobject/PhysicsArtifactComponent.h"
#include "gameobject/PhysicsPlayerControllerComponent.h"
#include "gameobject/PhysicsTerrainComponent.h"
#include "gameobject/PlanarReflectionComponent.h"
#include "gameobject/PlaneComponent.h"
#include "gameobject/PlanetTerraComponentBase.h"
#include "gameobject/PlatformComponentBase.h"
#include "gameobject/RectangleComponent.h"
#include "gameobject/ReflectionCameraComponent.h"
#include "gameobject/RoadComponentBase.h"
#include "gameobject/TerraComponent.h"
#include "gameobject/WallComponentBase.h"

#include "gameobject/WorkspaceComponents.h"
#include "main/Core.h"
#include "modules/InputDeviceModule.h"
#include "utilities/MathHelper.h"

#include "main/AppStateManager.h"
#include "modules/DeployResourceModule.h"
#include "modules/DotSceneExportModule.h"
#include "modules/DotSceneImportModule.h"

#include "RenderQueueEnums.h"

#include "OgreConfigFile.h"
#include "OgreLodConfig.h"
#include "OgreLodStrategyManager.h"
#include "OgreMesh2Serializer.h"
#include "OgreMeshLodGenerator.h"
#include "OgreMeshManager2.h"
#include "OgrePixelCountLodStrategy.h"

#include <limits>

namespace NOWA
{
    namespace
    {
        // Attention: A procedural component creates its mesh/item itself and hands it over to the game object. Such a game object is
        // usually static, and a static one does not take a transform set via undo/redo. Same as PhysicsArtifactComponent::init does:
        // set it dynamic for the transform and restore the old state afterwards.
        bool hasProceduralComponent(GameObject* gameObject)
        {
            const auto gameObjectComponents = gameObject->getComponents();
            for (size_t i = 0; i < gameObjectComponents->size(); i++)
            {
                if (true == std::get<COMPONENT>(gameObjectComponents->at(i))->isProcedural())
                {
                    return true;
                }
            }
            return false;
        }

        // Returns true, if the game object has been set dynamic and must be set static again via endProceduralTransform
        bool beginProceduralTransform(GameObject* gameObject)
        {
            if (true == gameObject->isDynamic() || false == hasProceduralComponent(gameObject))
            {
                return false;
            }
            gameObject->setDynamic(true);
            return true;
        }

        void endProceduralTransform(GameObject* gameObject, bool wasSetDynamic)
        {
            if (true == wasSetDynamic)
            {
                gameObject->setDynamic(false);
            }
        }

        // Attention: If a game object with a physics body has been moved via gizmo or properties panel (setKinematicPositionOrientation) while its node is dynamic
        // (always the case when selected), the body writes the transform into the interpolation buffer of the GraphicsModule (updateNodePosition). From then on
        // the node is tracked and updateAllTransforms() re-applies the buffered transform each frame. Undo/redo sets the transform directly
        // (setPositionOrientation -> setNodePosition), which does not touch that buffer, so the very next frame the dragged transform is applied again and undo/redo
        // seems to do nothing. Hence the restored transform is written into the buffer too.
        void syncTransformBuffer(GameObject* gameObject)
        {
            auto physicsComponent = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::PhysicsComponent>());
            if (nullptr == physicsComponent || nullptr == physicsComponent->getBody())
            {
                return;
            }

            Ogre::SceneNode* sceneNode = gameObject->getSceneNode();
            if (nullptr == sceneNode)
            {
                return;
            }

            NOWA::GraphicsModule::RenderCommand renderCommand = [sceneNode]()
            {
                NOWA::GraphicsModule::getInstance()->teleportNodePosition(sceneNode, sceneNode->getPosition(), false);
                NOWA::GraphicsModule::getInstance()->teleportNodeOrientation(sceneNode, sceneNode->getOrientation());
                NOWA::GraphicsModule::getInstance()->updateNodeScale(sceneNode, sceneNode->getScale(), false);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "EditorManager::syncTransformBuffer");
        }

        // Attention: A game object without a physics body can still own an active slot in the interpolation buffer of the GraphicsModule, left over from
        // the last simulation (a TagPoint, a Lua script or a teleport moved its node through updateNode*/teleportNode*). updateAllTransforms() re-applies that
        // slot every frame, but setNodePosition()/setNodeOrientation()/setNodeScale() do not touch the buffer. So a gizmo or properties move snapped back at once
        // to the old transform (e.g. DivingGogglesWorn could not be moved at all). Outside the simulation nothing interpolates such a node, so the slot is released.
        // The next updateNode*/teleportNode* call simply acquires a new one. Called once per selection or gizmo grab, not per frame.
        void releaseStaleNodeSlot(GameObject* gameObject)
        {
            if (nullptr == gameObject || nullptr == gameObject->getSceneNode())
            {
                return;
            }

            if (true == NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getIsSimulating())
            {
                return;
            }

            auto physicsComponent = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::PhysicsComponent>());
            if (nullptr != physicsComponent && nullptr != physicsComponent->getBody())
            {
                // Physics game objects keep their slot, they are synced through syncTransformBuffer / teleportNode*
                return;
            }

            NOWA::GraphicsModule::getInstance()->removeTrackedNode(gameObject->getSceneNode());
        }

        // Attention: The scene node of a physics game object reaches a new body transform only frames later through the interpolation buffers
        // (see gizmo drag lag in moveObjects). Rotate mode 2 read the position from the scene node but the orientation from the body, so each
        // frame rotated a stale position around the pivot: several selected bodies (cart + wheels) drifted apart and twisted, the more the
        // further they were rotated. Hence position and orientation always come from the body, and the node follows at once.
        void rotatePhysicsAroundPivot(GameObject* gameObject, PhysicsComponent* physicsComponent, const Ogre::Vector3& pivot, const Ogre::Quaternion& worldRotation)
        {
            const Ogre::Vector3 position = physicsComponent->getBody()->getPosition();
            const Ogre::Quaternion orientation = physicsComponent->getBody()->getOrientation();

            // Rotate position around the pivot, world space axis
            const Ogre::Vector3 newPosition = pivot + worldRotation * (position - pivot);
            Ogre::Quaternion newOrientation = worldRotation * orientation;
            newOrientation.normalise();

            physicsComponent->setKinematicPositionOrientation(newPosition, newOrientation);

            Ogre::SceneNode* sceneNode = gameObject->getSceneNode();
            if (nullptr != sceneNode)
            {
                NOWA::GraphicsModule::getInstance()->teleportNodePosition(sceneNode, newPosition, true);
                NOWA::GraphicsModule::getInstance()->teleportNodeOrientation(sceneNode, newOrientation);
                NOWA::GraphicsModule::getInstance()->setNodePosition(sceneNode, newPosition, true);
                NOWA::GraphicsModule::getInstance()->setNodeOrientation(sceneNode, newOrientation, true);
            }
        }
    }

    // Commands
    class GameObjectManipulationUndoCommand : public ICommand
    {
    public:
        GameObjectManipulationUndoCommand(std::vector<EditorManager::GameObjectData> oldGameObjectDataList, std::vector<unsigned long> gameObjectIds) : gameObjectIds(std::move(gameObjectIds)), oldGameObjectDataList(std::move(oldGameObjectDataList))
        {
        }

        virtual void undo(void) override
        {
            unsigned int i = 0;
            for (auto it = this->gameObjectIds.begin(); it != this->gameObjectIds.end(); ++it)
            {
                unsigned long id = *it;
                // Its just local here the game object ptr and my not cause any trouble
                GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(*it);
                if (nullptr == gameObjectPtr)
                {
                    continue;
                }
                // Scenario: If in simulation a game object has been deleted (e.g. via lua)
                // with GOC undo, then the game object id, is still present here, so a check must be made, else
                // the wrong GO's would be set undo!
                bool match = true;
                do
                {
                    if (this->oldGameObjectDataList[i].gameObjectId != 0 && gameObjectPtr->getId() != this->oldGameObjectDataList[i].gameObjectId)
                    {
                        i++;
                        match = false;
                    }
                    else
                    {
                        match = true;
                    }
                } while (false == match && i < this->oldGameObjectDataList.size());

                if (false == match)
                {
                    continue;
                }

                const bool wasSetDynamic = beginProceduralTransform(gameObjectPtr.get());

                auto physicsComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PhysicsComponent>());

                if (nullptr != physicsComponent && nullptr != physicsComponent->getBody())
                {
                    this->oldGameObjectDataList[i].newPosition = physicsComponent->getPosition();
                    this->oldGameObjectDataList[i].newScale = physicsComponent->getScale();
                    this->oldGameObjectDataList[i].newOrientation = physicsComponent->getOrientation();

                    physicsComponent->setPosition(this->oldGameObjectDataList[i].oldPosition);
                    physicsComponent->setScale(this->oldGameObjectDataList[i].oldScale);
                    physicsComponent->setOrientation(this->oldGameObjectDataList[i].oldOrientation);

                    // Special case: Reset the internal heading of the player controller, else it will be rotated differently each time, the simulation starts
                    auto physicsPlayerControllerCompPtr = boost::dynamic_pointer_cast<NOWA::PhysicsPlayerControllerComponent>(physicsComponent);
                    if (nullptr != physicsPlayerControllerCompPtr)
                    {
                        physicsPlayerControllerCompPtr->move(0.0f, 0.0f, this->oldGameObjectDataList[i].oldOrientation.getYaw());
                    }
                }
                else
                {
                    this->oldGameObjectDataList[i].newPosition = gameObjectPtr->getSceneNode()->getPosition();
                    this->oldGameObjectDataList[i].newScale = gameObjectPtr->getSceneNode()->getScale();
                    this->oldGameObjectDataList[i].newOrientation = gameObjectPtr->getSceneNode()->getOrientation();

                    Ogre::Vector3 restorePos = this->oldGameObjectDataList[i].oldPosition;
                    Ogre::Vector3 restoreScale = this->oldGameObjectDataList[i].oldScale;
                    Ogre::Quaternion restoreOrient = this->oldGameObjectDataList[i].oldOrientation;
                    Ogre::SceneNode* sceneNode = gameObjectPtr->getSceneNode();

                    gameObjectPtr->setAttributePosition(restorePos);
                    gameObjectPtr->setAttributeOrientation(restoreOrient);
                    gameObjectPtr->setAttributeScale(restoreScale);
                }

                syncTransformBuffer(gameObjectPtr.get());

                endProceduralTransform(gameObjectPtr.get(), wasSetDynamic);
                i++;
            }
        }

        virtual void redo(void)
        {
            unsigned int i = 0;
            for (auto it = this->gameObjectIds.begin(); it != this->gameObjectIds.end(); ++it)
            {
                GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(*it);
                if (nullptr == gameObjectPtr)
                {
                    continue;
                }

                bool match = true;
                do
                {
                    if (this->oldGameObjectDataList[i].gameObjectId != 0 && gameObjectPtr->getId() != this->oldGameObjectDataList[i].gameObjectId)
                    {
                        i++;
                        match = false;
                    }
                    else
                    {
                        match = true;
                    }
                } while (false == match && i < this->oldGameObjectDataList.size());

                if (false == match)
                {
                    continue;
                }

                const bool wasSetDynamic = beginProceduralTransform(gameObjectPtr.get());

                auto physicsComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PhysicsComponent>());

                if (nullptr != physicsComponent && physicsComponent->getBody() != nullptr)
                {
                    physicsComponent->setPosition(this->oldGameObjectDataList[i].newPosition);
                    physicsComponent->setScale(this->oldGameObjectDataList[i].newScale);
                    physicsComponent->setOrientation(this->oldGameObjectDataList[i].newOrientation);

                    // Special case: Reset the internal heading of the player controller, else it will be rotated differently each time, the simulation starts
                    auto physicsPlayerControllerCompPtr = boost::dynamic_pointer_cast<NOWA::PhysicsPlayerControllerComponent>(physicsComponent);
                    if (nullptr != physicsPlayerControllerCompPtr)
                    {
                        physicsPlayerControllerCompPtr->move(0.0f, 0.0f, this->oldGameObjectDataList[i].newOrientation.getYaw());
                    }
                }
                else
                {
                    Ogre::Vector3 restorePos = this->oldGameObjectDataList[i].newPosition;
                    Ogre::Vector3 restoreScale = this->oldGameObjectDataList[i].newScale;
                    Ogre::Quaternion restoreOrient = this->oldGameObjectDataList[i].newOrientation;
                    Ogre::SceneNode* sceneNode = gameObjectPtr->getSceneNode();

                    gameObjectPtr->setAttributePosition(restorePos);
                    gameObjectPtr->setAttributeOrientation(restoreOrient);
                    gameObjectPtr->setAttributeScale(restoreScale);
                }

                syncTransformBuffer(gameObjectPtr.get());

                endProceduralTransform(gameObjectPtr.get(), wasSetDynamic);
                i++;
            }

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

    private:
        std::vector<EditorManager::GameObjectData> oldGameObjectDataList;
        std::vector<unsigned long> gameObjectIds;
    };

    ////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class AttributeGameObjectUndoCommand : public ICommand
    {
    public:
        AttributeGameObjectUndoCommand(std::vector<EditorManager::GameObjectData> oldGameObjectDataList) : oldGameObjectDataList(std::move(oldGameObjectDataList))
        {
        }

        virtual ~AttributeGameObjectUndoCommand()
        {
            for (size_t i = 0; i < this->oldGameObjectDataList.size(); i++)
            {
                // Pointer data has been cloned in snapshot, so it must be deleted
                if (this->oldGameObjectDataList[i].oldAttribute)
                {
                    delete this->oldGameObjectDataList[i].oldAttribute;
                    this->oldGameObjectDataList[i].oldAttribute = nullptr;
                }
                if (this->oldGameObjectDataList[i].newAttribute)
                {
                    delete this->oldGameObjectDataList[i].newAttribute;
                    this->oldGameObjectDataList[i].oldAttribute = nullptr;
                }
            }
        }

        virtual void undo(void) override
        {
            size_t count = oldGameObjectDataList.size();
            for (size_t i = 0; i < count; i++)
            {
                // Get the old attribute of the old game object and set the value
                GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(oldGameObjectDataList[i].gameObjectId);
                if (nullptr == gameObjectPtr)
                {
                    continue;
                }

                const bool wasSetDynamic = beginProceduralTransform(gameObjectPtr.get());

                gameObjectPtr->actualizeValue(this->oldGameObjectDataList[i].oldAttribute);

                // Special treatment for transform
                if ("Position" == this->oldGameObjectDataList[i].oldAttribute->getName())
                {
                    auto physicsComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PhysicsComponent>());
                    if (nullptr != physicsComponent && physicsComponent->getBody() != nullptr)
                    {
                        physicsComponent->setPosition(this->oldGameObjectDataList[i].oldAttribute->getVector3());
                    }
                }
                else if ("Scale" == this->oldGameObjectDataList[i].oldAttribute->getName())
                {
                    auto physicsComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PhysicsComponent>());
                    if (nullptr != physicsComponent && physicsComponent->getBody() != nullptr)
                    {
                        physicsComponent->setScale(this->oldGameObjectDataList[i].oldAttribute->getVector3());
                    }
                }
                else if ("Orientation" == this->oldGameObjectDataList[i].oldAttribute->getName())
                {
                    auto physicsComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PhysicsComponent>());
                    if (nullptr != physicsComponent && physicsComponent->getBody() != nullptr)
                    {
                        Ogre::Vector3 degreeOrientation = this->oldGameObjectDataList[i].oldAttribute->getVector3();
                        physicsComponent->setOrientation(MathHelper::getInstance()->degreesToQuat(degreeOrientation));
                    }
                }
                else if ("Category" == this->oldGameObjectDataList[i].oldAttribute->getName())
                {
                    auto physicsComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PhysicsComponent>());
                    if (nullptr != physicsComponent && physicsComponent->getBody() != nullptr)
                    {
                        physicsComponent->getBody()->setType(this->oldGameObjectDataList[i].oldAttribute->getUInt());
                    }
                }

                syncTransformBuffer(gameObjectPtr.get());

                endProceduralTransform(gameObjectPtr.get(), wasSetDynamic);
            }

            if (count > 0)
            {
                boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshGui(new NOWA::EventDataRefreshGui());
                AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshGui);
            }
        }

        virtual void redo(void)
        {
            // For redo its different for transform as for undo. For redo, the relative data must be set, because in the newAttribute, the relative values are stored
            // and for undo, the current old absolute transform for each object
            size_t count = oldGameObjectDataList.size();
            for (size_t i = 0; i < count; i++)
            {
                // Get the new attribute of the new game object and set the value
                GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(oldGameObjectDataList[i].gameObjectId);
                if (nullptr == gameObjectPtr)
                {
                    continue;
                }

                const bool wasSetDynamic = beginProceduralTransform(gameObjectPtr.get());

                gameObjectPtr->actualizeValue(this->oldGameObjectDataList[i].newAttribute);

                // Special treatment for transform
                if ("Position" == this->oldGameObjectDataList[i].newAttribute->getName())
                {
                    auto physicsComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PhysicsComponent>());
                    if (nullptr != physicsComponent && physicsComponent->getBody() != nullptr)
                    {
                        // if its just for one game object, set position absolute, else translate because for several setting new value, translation is done
                        if (1 == count)
                        {
                            physicsComponent->setPosition(this->oldGameObjectDataList[i].newAttribute->getVector3());
                        }
                        else
                        {
                            physicsComponent->translate(this->oldGameObjectDataList[i].newAttribute->getVector3());
                        }
                    }
                }
                else if ("Scale" == this->oldGameObjectDataList[i].newAttribute->getName())
                {
                    auto physicsComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PhysicsComponent>());
                    if (nullptr != physicsComponent && physicsComponent->getBody() != nullptr)
                    {
                        if (1 == count)
                        {
                            physicsComponent->setScale(this->oldGameObjectDataList[i].newAttribute->getVector3());
                        }
                        else
                        {
                            physicsComponent->setScale(physicsComponent->getScale() + this->oldGameObjectDataList[i].newAttribute->getVector3());
                        }
                    }
                }
                else if ("Orientation" == this->oldGameObjectDataList[i].newAttribute->getName())
                {
                    auto physicsComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PhysicsComponent>());
                    if (nullptr != physicsComponent && physicsComponent->getBody() != nullptr)
                    {
                        Ogre::Vector3 degreeOrientation = this->oldGameObjectDataList[i].newAttribute->getVector3();
                        if (1 == count)
                        {
                            physicsComponent->setOrientation(MathHelper::getInstance()->degreesToQuat(degreeOrientation));
                        }
                        else
                        {
                            physicsComponent->rotate(MathHelper::getInstance()->degreesToQuat(degreeOrientation));
                        }
                    }
                }
                else if ("Category" == this->oldGameObjectDataList[i].oldAttribute->getName())
                {
                    auto physicsComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PhysicsComponent>());
                    if (nullptr != physicsComponent && physicsComponent->getBody() != nullptr)
                    {
                        physicsComponent->getBody()->setType(this->oldGameObjectDataList[i].newAttribute->getUInt());
                    }
                }

                syncTransformBuffer(gameObjectPtr.get());

                endProceduralTransform(gameObjectPtr.get(), wasSetDynamic);
            }
            if (count > 0)
            {
                boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshGui(new NOWA::EventDataRefreshGui());
                AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshGui);
            }
        }

    private:
        std::vector<EditorManager::GameObjectData> oldGameObjectDataList;
    };

    ////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Attention: What if via delete command the game object is deleted, is this game object component still valid? Maybe I need also Ids to get the GameObjectComponent from the ID?
    class AttributeGameObjectComponentUndoCommand : public ICommand
    {
    public:
        AttributeGameObjectComponentUndoCommand(std::vector<EditorManager::GameObjectData> oldGameObjectDataList) : oldGameObjectDataList(std::move(oldGameObjectDataList))
        {
        }

        virtual ~AttributeGameObjectComponentUndoCommand()
        {
            // Pointer data has been cloned in snapshot, so it must be deleted
            for (size_t i = 0; i < this->oldGameObjectDataList.size(); i++)
            {
                // Pointer data has been cloned in snapshot, so it must be deleted
                if (this->oldGameObjectDataList[i].oldAttribute)
                {
                    delete this->oldGameObjectDataList[i].oldAttribute;
                    this->oldGameObjectDataList[i].oldAttribute = nullptr;
                }
                if (this->oldGameObjectDataList[i].newAttribute)
                {
                    delete this->oldGameObjectDataList[i].newAttribute;
                    this->oldGameObjectDataList[i].oldAttribute = nullptr;
                }
            }
        }

        virtual void undo(void) override
        {
            // Get the old attribute of the old game object and set the value
            size_t count = oldGameObjectDataList.size();
            for (size_t i = 0; i < count; i++)
            {
                // Get the old attribute of the old game object and set the value
                GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(oldGameObjectDataList[i].gameObjectId);
                if (nullptr == gameObjectPtr)
                {
                    continue;
                }

                auto gameObjectCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponentByIndex(this->oldGameObjectDataList[i].componentIndex));
                if (nullptr != gameObjectCompPtr)
                {
                    gameObjectCompPtr->actualizeValue(this->oldGameObjectDataList[i].oldAttribute);
                }
            }

            if (count > 0)
            {
                boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshGui(new NOWA::EventDataRefreshGui());
                AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshGui);
            }
        }

        virtual void redo(void)
        {
            // Get the new attribute of the new game object and set the value
            size_t count = oldGameObjectDataList.size();
            for (size_t i = 0; i < count; i++)
            {
                // Get the old attribute of the old game object and set the value
                GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(oldGameObjectDataList[i].gameObjectId);
                if (nullptr == gameObjectPtr)
                {
                    continue;
                }
                auto gameObjectCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponentByIndex(this->oldGameObjectDataList[i].componentIndex));
                if (nullptr != gameObjectCompPtr)
                {
                    gameObjectCompPtr->actualizeValue(this->oldGameObjectDataList[i].newAttribute);
                }
            }

            if (count > 0)
            {
                boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshGui(new NOWA::EventDataRefreshGui());
                AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshGui);
            }
        }

    private:
        std::vector<EditorManager::GameObjectData> oldGameObjectDataList;
    };

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class AddGameObjectUndoCommand : public ICommand
    {
    public:
        AddGameObjectUndoCommand(Ogre::SceneManager* sceneManager, Ogre::SceneNode* placeNode, std::vector<Ogre::String> meshData, NOWA::eType type, unsigned int descriptorId, EditorManager* editorManager) :
            sceneManager(sceneManager),
            position(placeNode->getPosition()),
            scale(placeNode->getScale()),
            orientation(placeNode->getOrientation()),
            meshData(meshData),
            type(type),
            descriptorId(descriptorId),
            objectNode(nullptr),
            id(0),
            editorManager(editorManager)
        {
            this->redo();
        }

        virtual ~AddGameObjectUndoCommand()
        {
        }

        virtual void undo(void) override
        {
            if (0 != this->id)
            {
                AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObject(this->id);
            }
        }

        virtual void redo(void) override
        {
            // ITEM has no descriptor by design — nullptr is the correct result.
            // Every other eType must have a registered descriptor.
            const auto* desc = GameObjectFactory::getInstance()->findTypeDescriptor(this->descriptorId);

            if (nullptr != desc && desc->forceZeroTransform)
            {
                this->position = Ogre::Vector3::ZERO;
                this->orientation = Ogre::Quaternion::IDENTITY;
                this->scale = Ogre::Vector3::UNIT_SCALE;
            }

            this->objectNode = this->sceneManager->getRootSceneNode()->createChildSceneNode(Ogre::SCENE_STATIC);
            this->objectNode->setPosition(this->position);
            this->objectNode->setScale(this->scale);
            this->objectNode->setOrientation(this->orientation);

            if (0 == this->id)
            {
                this->id = NOWA::makeUniqueID();
            }

            Ogre::String meshName = this->meshData[0];
            Ogre::MovableObject* newMovableObject = nullptr;

            // desc == nullptr -> ITEM: mesh file chosen by the user in the asset browser.
            // desc with needsMeshItem=true  -> placeholderMeshName stored in meshData[0]
            //     by attachMeshToPlaceNode; becomes the persistent Ogre::Item.
            // desc with needsMeshItem=false -> no Ogre::Item; displayName drives naming.
            if (nullptr == desc || desc->needsMeshItem)
            {
                Ogre::Item* newItem = this->sceneManager->createItem(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, Ogre::SCENE_STATIC);

                this->objectNode->attachObject(newItem);
                newMovableObject = newItem;

                for (size_t i = 1; i < this->meshData.size(); i++)
                {
                    newItem->getSubItem(i - 1)->setDatablock(this->meshData[i]);
                }

                size_t dotPos = meshName.find('.');
                if (Ogre::String::npos != dotPos)
                {
                    meshName = meshName.substr(0, dotPos);
                }
            }

            if (nullptr != desc)
            {
                meshName = desc->displayName;
            }

            Ogre::String gameObjectName = meshName + "_0";
            AppStateManager::getSingletonPtr()->getGameObjectController()->getValidatedGameObjectName(gameObjectName);

            if (nullptr != newMovableObject)
            {
                newMovableObject->setName(gameObjectName);
            }

            this->objectNode->setName(gameObjectName);

            GameObjectPtr gameObjectPtr = GameObjectFactory::getInstance()->createGameObject(this->sceneManager, this->objectNode, newMovableObject, this->type, this->id);

            if (nullptr != gameObjectPtr && nullptr != desc)
            {
                gameObjectPtr->setDefaultDirection(desc->defaultDirection);

                if (desc->preComponentsCallback)
                {
                    desc->preComponentsCallback();
                }

                for (const Ogre::String& compName : desc->autoComponents)
                {
                    if (desc->guardWithPluginCheck && !GameObjectFactory::getInstance()->getComponentFactory()->hasComponent(compName))
                    {
                        continue;
                    }

                    const bool isNewComponent = desc->enterMeshModifyMode;
                    GameObjectFactory::getInstance()->createComponent(gameObjectPtr, compName, isNewComponent);
                }

                if (desc->postComponentsCallback)
                {
                    desc->postComponentsCallback();
                }

                if (desc->enterMeshModifyMode)
                {
                    this->editorManager->currentPlaceType = NOWA::eType::NONE;
                    this->editorManager->setManipulationMode(EditorManager::EDITOR_MESH_MODIFY_MODE);
                }
            }

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

    private:
        Ogre::SceneManager* sceneManager;
        Ogre::SceneNode* objectNode;
        Ogre::Vector3 position;
        Ogre::Vector3 scale;
        Ogre::Quaternion orientation;
        std::vector<Ogre::String> meshData;
        NOWA::eType type;
        unsigned long id;
        unsigned int descriptorId;
        EditorManager* editorManager;
    };

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class AddComponentUndoCommand : public ICommand
    {
    public:
        AddComponentUndoCommand(std::vector<unsigned long> gameObjectIds, const Ogre::String& componentClassName, bool newComponent) : gameObjectIds(gameObjectIds), componentClassName(componentClassName), newComponent(newComponent)
        {
            this->componentsOccurrenceIndex.resize(this->gameObjectIds.size());
            this->redo();
        }

        virtual ~AddComponentUndoCommand()
        {
        }

        virtual void undo(void) override
        {
            for (size_t i = 0; i < this->gameObjectIds.size(); i++)
            {
                GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectIds[i]);
                if (nullptr != gameObjectPtr)
                {
                    gameObjectPtr->deleteComponent(this->componentClassName, this->componentsOccurrenceIndex[i]);
                }
            }
        }

        virtual void redo(void) override
        {
            for (size_t i = 0; i < this->gameObjectIds.size(); i++)
            {
                // Ptr's are required so get from the internal game objects id the game object ptr
                NOWA::GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectIds[i]);
                if (nullptr != gameObjectPtr)
                {
                    // No post init etc. necessary, since its done inside createComponent
                    auto gameObjectCompPtr = GameObjectFactory::getInstance()->createComponent(gameObjectPtr, this->componentClassName, newComponent);
                    if (nullptr != gameObjectCompPtr)
                    {
                        // Save the occurrence index for deletion
                        this->componentsOccurrenceIndex[i] = gameObjectCompPtr->getOccurrenceIndex();
                        // If its e.g. the buoyancy component, change the current category name to the required one
                        /*if (BuoyancyComponent::getStaticClassName() == this->componentClassName)
                        {
                            gameObjectPtr->changeCategory(gameObjectPtr->getCategory(), BuoyancyComponent::getStaticRequiredCategory());
                        }*/
                        /*else if (PhysicsAttractorComponent::getStaticClassName() == this->componentClassName)
                        {
                            gameObjectPtr->changeCategory(gameObjectPtr->getCategory(), PhysicsAttractorComponent::getStaticRequiredCategory());
                        }*/
                    }
                }
            }
        }

    private:
        std::vector<unsigned long> gameObjectIds;
        Ogre::String componentClassName;
        std::vector<unsigned int> componentsOccurrenceIndex;
        bool newComponent;
    };

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class DeleteComponentUndoCommand : public ICommand
    {
    public:
        DeleteComponentUndoCommand(std::vector<unsigned long> gameObjectIds, unsigned int index) : gameObjectIds(gameObjectIds), index(index)
        {
            this->componentsToAddStream.resize(this->gameObjectIds.size());
            this->deleteComponent();
        }

        virtual ~DeleteComponentUndoCommand()
        {
        }

        virtual void undo(void) override
        {
            this->createComponent();
        }

        virtual void redo(void) override
        {
            this->deleteComponent();
        }

    private:
        void deleteComponent(void)
        {
            for (size_t i = 0; i < this->gameObjectIds.size(); i++)
            {
                // Add stream for each game objects component, because each component can have different values, when being deleted, and when restored, those values must be restored
                rapidxml::xml_document<> doc;
                // xml_node<>* userDataXML = doc.allocate_node(node_element, "userData");
                rapidxml::xml_node<>* propertyXML = doc.allocate_node(rapidxml::node_element, "userData");

                GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectIds[i]);
                if (nullptr != gameObjectPtr)
                {
                    // Write component data
                    auto gameObjectCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponentByIndex(this->index));
                    if (nullptr != gameObjectCompPtr)
                    {
                        // Give change to react if a component has been manually deleted in a editor
                        boost::shared_ptr<EventDataDeleteComponent> eventDataDeleteComponent(new EventDataDeleteComponent(gameObjectPtr->getId(), gameObjectCompPtr->getClassName(), gameObjectCompPtr->getIndex()));
                        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataDeleteComponent);

                        gameObjectCompPtr->writeXML(propertyXML, doc);
                        gameObjectPtr->deleteComponentByIndex(this->index);
                    }
                }

                doc.append_node(propertyXML);

                std::ostrstream out;
                out << doc;
                out << '\0';
                // Set the stream
                this->componentsToAddStream[i] = out.str();
            }
        }

        void createComponent(void)
        {
            // For collision serializaion
            Ogre::String fileName = Core::getSingletonPtr()->getSectionPath("Projects")[0];

            for (size_t i = 0; i < this->gameObjectIds.size(); i++)
            {
                rapidxml::xml_document<> XMLDoc;

                // There are x-streams for x-components, because it may be that a user deleted the component of x-game objects, so that data must be restored again
                std::vector<char> sceneCopy(this->componentsToAddStream[i].begin(), this->componentsToAddStream[i].end());
                sceneCopy.emplace_back('\0');
                try
                {
                    XMLDoc.parse<0>(&sceneCopy[0]);
                }
                catch (rapidxml::parse_error& error)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[EditorManager] Could not parse node: " + Ogre::String(error.what()) + " at: " + Ogre::String(error.where<char>()));
                    throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[EditorManager] Could not parse node: " + Ogre::String(error.what()) + " at: " + Ogre::String(error.where<char>()) + "\n", "NOWA");
                }

                rapidxml::xml_node<>* userDataElement = XMLDoc.first_node("userData");
                rapidxml::xml_node<>* propertyElement = userDataElement->first_node("property");
                if (nullptr != propertyElement)
                {
                    GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectIds[i]);
                    if (nullptr != gameObjectPtr)
                    {
                        // Component is created from xml, but post init is not done
                        GameObjectCompPtr componentPtr = GameObjectFactory::getInstance()->createComponent(propertyElement, fileName, gameObjectPtr);
                        if (componentPtr)
                        {

                            // Add circular association in order, that a component can call the owner gameobject and over that, another component to use its functionality
                            componentPtr->setOwner(gameObjectPtr);
                            gameObjectPtr->insertComponent(componentPtr, this->index);

                            // Do not forget to post init the component, so that necessary data like collision hull will be created
                            if (!componentPtr->postInit())
                            {
                                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                                    "[DeleteComponentUndoCommand]: Error: Could not post init component during undo: " + componentPtr->getClassName() + " for game object: " + gameObjectPtr->getName());
                            }
                        }
                    }
                }
            }
        }

    private:
        std::vector<unsigned long> gameObjectIds;
        unsigned int index;
        std::vector<Ogre::String> componentsToAddStream;
    };

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class CloneGameObjectGroupUndoCommand : public ICommand
    {
    public:
        CloneGameObjectGroupUndoCommand(EditorManager* editorManager, std::vector<unsigned long> gameObjectIds) :
            editorManager(editorManager),
            gameObjectIds(gameObjectIds),
            dotSceneExportModule(new DotSceneExportModule()),
            dotSceneImportModule(new DotSceneImportModule(editorManager->getSceneManager()))
        {
            // Resize with zero, because the id's will be filled later
            this->gameObjectClonedIds.resize(this->gameObjectIds.size(), 0);
            this->redo();
        }

        virtual ~CloneGameObjectGroupUndoCommand()
        {
        }

        virtual void undo(void) override
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                AppStateManager::getSingletonPtr()->getGameObjectController()->stop();

                rapidxml::xml_document<> doc;
                rapidxml::xml_node<>* nodesXML = doc.allocate_node(rapidxml::node_element, "nodes");
                for (size_t i = 0; i < this->gameObjectIds.size(); i++)
                {
                    // Store the cloned game objects in stream and delete them from scene
                    GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectClonedIds[i]);
                    if (nullptr != gameObjectPtr)
                    {
                        // Write all the game object data to stream

                        this->dotSceneExportModule->exportNode(gameObjectPtr->getSceneNode(), nodesXML, doc, true, false);
                        AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObject(gameObjectPtr);
                    }
                    else
                    {
                        // If the to be cloned game object does no more exist, e.g. prior deleted, cloning is no more possible
                        this->gameObjectIds.clear();
                        this->gameObjectClonedIds.clear();
                        break;
                    }
                }
                doc.append_node(nodesXML);

                std::ostrstream out;
                out << doc;
                out << '\0';
                // Set the stream
                this->gameObjectsToAddStream = out.str();
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "CloneGameObjectGroupUndoCommand::undo");

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

        virtual void redo(void) override
        {
            // First disconnect game objects, because during clone, when there are joint components etc. only those to be cloned joint components may be in a list
            // to find the new predecessor. If there would be all other, a wrong predecessor joint could be found!
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->editorManager->getSelectionManager()->clearSelection();
                AppStateManager::getSingletonPtr()->getGameObjectController()->stop();

                if (false == this->gameObjectsToAddStream.empty())
                {
                    // If the cloned game objects had been deleted, their ids are also gone, so get them from stream
                    this->createGameObjects();
                }
                else
                {
                    for (size_t i = 0; i < this->gameObjectIds.size(); i++)
                    {
                        // Clone with the clone target id to get the same game object id, as the one that had been deleted in undo
                        GameObjectPtr clonedGameObject = AppStateManager::getSingletonPtr()->getGameObjectController()->clone(this->gameObjectIds[i], nullptr, this->gameObjectClonedIds[i]);
                        if (nullptr != clonedGameObject)
                        {
                            this->editorManager->getSelectionManager()->select(clonedGameObject->getId());
                            // Important: Set the cloned name, for undo redo
                            this->gameObjectClonedIds[i] = clonedGameObject->getId();
                        }
                        else
                        {
                            // If the to be cloned game object does no more exist, e.g. prior deleted, cloning is no more possible
                            this->gameObjectIds.clear();
                            this->gameObjectClonedIds.clear();
                            break;
                        }
                    }
                }

                // Connect just after cloning, so that onCloned and connect is called. E.g. for joints its necessary to call it right after cloning, so that
                // the correct predecssor via priorId can be found and set to another id, so that when cloned a second time, it will not be found again!
                // But only for the cloned ones
                // Internally game object component can react on onCloned method and search for its target game object that has been cloned by its prior id
                AppStateManager::getSingletonPtr()->getGameObjectController()->connectClonedGameObjects(this->gameObjectClonedIds);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CloneGameObjectGroupUndoCommand::redo");

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

        void createGameObjects(void)
        {
            rapidxml::xml_document<> XMLDoc;
            rapidxml::xml_node<>* xmlNodes;

            std::vector<char> sceneCopy(this->gameObjectsToAddStream.begin(), this->gameObjectsToAddStream.end());
            sceneCopy.emplace_back('\0');
            try
            {
                XMLDoc.parse<0>(&sceneCopy[0]);
            }
            catch (rapidxml::parse_error& error)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[EditorManager] Could not parse node: " + Ogre::String(error.what()) + " at: " + Ogre::String(error.where<char>()));
                throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[EditorManager] Could not parse node: " + Ogre::String(error.what()) + " at: " + Ogre::String(error.where<char>()) + "\n", "NOWA");
            }

            xmlNodes = XMLDoc.first_node("nodes");
            this->dotSceneImportModule->processNodes(xmlNodes);
        }

    private:
        EditorManager* editorManager;
        std::vector<unsigned long> gameObjectIds;
        std::vector<unsigned long> gameObjectClonedIds;
        Ogre::String gameObjectsToAddStream;
        DotSceneExportModule* dotSceneExportModule;
        DotSceneImportModule* dotSceneImportModule;
    };

    class CloneGameObjectsUndoCommand : public ICommand
    {
    public:
        CloneGameObjectsUndoCommand(EditorManager* editorManager, std::vector<unsigned long> gameObjectIds) : editorManager(editorManager), gameObjectIds(gameObjectIds)
        {
            // Resize with zero, because the id's will be filled later
            this->gameObjectClonedIds.resize(this->gameObjectIds.size(), 0);
            this->redo();
        }

        virtual ~CloneGameObjectsUndoCommand()
        {
        }

        virtual void undo(void) override
        {
            AppStateManager::getSingletonPtr()->getGameObjectController()->stop();

            for (size_t i = 0; i < this->gameObjectIds.size(); i++)
            {
                GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectClonedIds[i]);
                if (nullptr != gameObjectPtr)
                {
                    AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObject(gameObjectPtr);
                }
                else
                {
                    // If the to be cloned game object does no more exist, e.g. prior deleted, cloning is no more possible
                    this->gameObjectIds.clear();
                    this->gameObjectClonedIds.clear();
                    break;
                }
            }

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

        virtual void redo(void) override
        {
            AppStateManager::getSingletonPtr()->getGameObjectController()->stop();

            this->editorManager->getSelectionManager()->clearSelection();
            // First disconnect game objects, because during clone, when there are joint components etc. only those to be cloned joint components may be in a list
            // to find the new predecessor. If there would be all other, a wrong predecessor joint could be found!

            for (size_t i = 0; i < this->gameObjectIds.size(); i++)
            {
                // Clone with the clone target id to get the same game object id, as the one that had been deleted in undo
                GameObjectPtr clonedGameObject = AppStateManager::getSingletonPtr()->getGameObjectController()->clone(this->gameObjectIds[i], nullptr, this->gameObjectClonedIds[i]);
                if (nullptr != clonedGameObject)
                {
                    this->editorManager->getSelectionManager()->select(clonedGameObject->getId());
                    // Important: Set the cloned name, for undo redo
                    this->gameObjectClonedIds[i] = clonedGameObject->getId();
                }
                else
                {
                    // If the to be cloned game object does no more exist, e.g. prior deleted, cloning is no more possible
                    this->gameObjectIds.clear();
                    this->gameObjectClonedIds.clear();
                    break;
                }
            }
            // Connect just after cloning, so that onCloned and connect is called. E.g. for joints its necessary to call it right after cloning, so that
            // the correct predecssor via priorId can be found and set to another id, so that when cloned a second time, it will not be found again!
            // But only for the cloned ones
            // Internally game object component can react on onCloned method and search for its target game object that has been cloned by its prior id
            AppStateManager::getSingletonPtr()->getGameObjectController()->connectClonedGameObjects(this->gameObjectClonedIds);

            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->editorManager->setManipulationMode(EditorManager::EDITOR_TRANSLATE_MODE);
                this->editorManager->setGizmoToGameObjectsCenter();
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CloneGameObjectsUndoCommand::redo");

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

    private:
        EditorManager* editorManager;
        std::vector<unsigned long> gameObjectIds;
        std::vector<unsigned long> gameObjectClonedIds;
        bool changeToTranslateMode;
    };

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class CameraPositionUndoCommand : public ICommand
    {
    public:
        CameraPositionUndoCommand(Ogre::Camera* camera) : camera(camera), oldPosition(camera->getPositionForViewUpdate()), newPosition(Ogre::Vector3::ZERO)
        {
        }

        virtual void undo(void) override
        {
            this->newPosition = this->camera->getPosition();

            auto baseCamera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCameraBehavior(this->camera);
            if (nullptr != baseCamera)
            {
                baseCamera->snapToPosition(this->oldPosition);
            }
        }

        virtual void redo(void) override
        {
            auto baseCamera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCameraBehavior(this->camera);
            if (nullptr != baseCamera)
            {
                baseCamera->snapToPosition(this->newPosition);
            }
        }

    private:
        Ogre::Vector3 newPosition;
        Ogre::Vector3 oldPosition;
        Ogre::Camera* camera;
    };

    //////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class CameraOrientationUndoCommand : public ICommand
    {
    public:
        CameraOrientationUndoCommand(Ogre::Camera* camera) : camera(camera), oldOrientation(camera->getOrientationForViewUpdate()), newOrientation(Ogre::Quaternion::IDENTITY)
        {
        }

        virtual void undo(void) override
        {
            this->newOrientation = this->camera->getOrientation();
            auto baseCamera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCameraBehavior(this->camera);
            if (nullptr != baseCamera)
            {
                baseCamera->snapToOrientation(this->oldOrientation);
            }
        }

        virtual void redo(void) override
        {
            auto baseCamera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCameraBehavior(this->camera);
            if (nullptr != baseCamera)
            {
                baseCamera->snapToOrientation(this->newOrientation);
            }
        }

    private:
        Ogre::Quaternion oldOrientation;
        Ogre::Quaternion newOrientation;
        Ogre::Camera* camera;
    };

    //////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class CameraTransformUndoCommand : public ICommand
    {
    public:
        CameraTransformUndoCommand(Ogre::Camera* camera) :
            camera(camera),
            oldPosition(camera->getPositionForViewUpdate()),
            newPosition(Ogre::Vector3::ZERO),
            oldOrientation(camera->getOrientationForViewUpdate()),
            newOrientation(Ogre::Quaternion::IDENTITY)
        {
        }

        virtual void undo(void) override
        {
            this->newPosition = this->camera->getPosition();
            this->newOrientation = this->camera->getOrientation();
            auto baseCamera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCameraBehavior(this->camera);
            if (nullptr != baseCamera)
            {
                baseCamera->snapToPosition(this->oldPosition);
                baseCamera->snapToOrientation(this->oldOrientation);
            }
        }

        virtual void redo(void) override
        {
            auto baseCamera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCameraBehavior(this->camera);
            if (nullptr != baseCamera)
            {
                baseCamera->snapToPosition(this->newPosition);
                baseCamera->snapToOrientation(this->newOrientation);
            }
        }

    private:
        Ogre::Camera* camera;
        Ogre::Vector3 newPosition;
        Ogre::Vector3 oldPosition;
        Ogre::Quaternion oldOrientation;
        Ogre::Quaternion newOrientation;
    };

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    class TerrainModifyUndoCommand : public ICommand
    {
    public:
        TerrainModifyUndoCommand(const std::vector<Ogre::uint16>& oldHeightData, const std::vector<Ogre::uint16>& newHeightData, unsigned long gameObjectId, bool isAdditional = false) :
            oldHeightData(oldHeightData),
            newHeightData(newHeightData),
            gameObjectId(gameObjectId)
        {
            this->isAdditional = isAdditional;
        }

        virtual void undo(void) override
        {
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectId);

            if (nullptr == gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[TerrainModifyUndoCommand] undo: GameObject not found (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            auto terraComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::TerraComponent>());

            if (nullptr == terraComponent)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[TerrainModifyUndoCommand] undo: TerraComponent not found");
                return;
            }

            terraComponent->setHeightData(this->oldHeightData);

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

        virtual void redo(void) override
        {
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectId);

            if (nullptr == gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[TerrainModifyUndoCommand] redo: GameObject not found (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            auto terraComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::TerraComponent>());

            if (nullptr == terraComponent)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[TerrainModifyUndoCommand] redo: TerraComponent not found");
                return;
            }

            terraComponent->setHeightData(this->newHeightData);

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

    private:
        std::vector<Ogre::uint16> oldHeightData;
        std::vector<Ogre::uint16> newHeightData;
        unsigned long gameObjectId; // <- Store ID instead of pointer
    };

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    class TerrainPaintUndoCommand : public ICommand
    {
    public:
        TerrainPaintUndoCommand(const std::vector<Ogre::uint8>& oldBlendWeightData, const std::vector<Ogre::uint8>& newBlendWeightData, unsigned long gameObjectId, bool isAdditional = false) :
            oldBlendWeightData(oldBlendWeightData),
            newBlendWeightData(newBlendWeightData),
            gameObjectId(gameObjectId)
        {
            this->isAdditional = isAdditional;
        }

        virtual void undo(void) override
        {
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectId);

            if (nullptr == gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[TerrainPaintUndoCommand] undo: GameObject not found (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            auto terraComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::TerraComponent>());

            if (nullptr == terraComponent)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[TerrainPaintUndoCommand] undo: TerraComponent not found");
                return;
            }

            terraComponent->setBlendWeightData(this->oldBlendWeightData);
        }

        virtual void redo(void) override
        {
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectId);

            if (nullptr == gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[TerrainPaintUndoCommand] redo: GameObject not found (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            auto terraComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::TerraComponent>());

            if (nullptr == terraComponent)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[TerrainPaintUndoCommand] redo: TerraComponent not found");
                return;
            }

            terraComponent->setBlendWeightData(this->newBlendWeightData);
        }

    private:
        std::vector<Ogre::uint8> oldBlendWeightData;
        std::vector<Ogre::uint8> newBlendWeightData;
        unsigned long gameObjectId; // <- Store ID instead of pointer
    };

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    class RoadModifyUndoCommand : public ICommand
    {
    public:
        RoadModifyUndoCommand(const std::vector<unsigned char>& oldRoadData, const std::vector<unsigned char>& newRoadData, unsigned long gameObjectId, bool isAdditional = false) :
            oldRoadData(oldRoadData),
            newRoadData(newRoadData),
            gameObjectId(gameObjectId)
        {
            this->isAdditional = isAdditional;
        }

        virtual void undo(void) override
        {
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectId);

            if (nullptr == gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[RoadModifyUndoCommand] undo: GameObject not found (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            auto roadComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::RoadComponentBase>());

            if (nullptr == roadComponentBase)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[RoadModifyUndoCommand] undo: RoadComponentBase not found");
                return;
            }

            roadComponentBase->setRoadData(this->oldRoadData);

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

        virtual void redo(void) override
        {
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectId);

            if (nullptr == gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[RoadModifyUndoCommand] redo: GameObject not found (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            auto roadComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::RoadComponentBase>());

            if (nullptr == roadComponentBase)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[RoadModifyUndoCommand] redo: RoadComponentBase not found");
                return;
            }

            roadComponentBase->setRoadData(this->newRoadData);

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

    private:
        std::vector<unsigned char> oldRoadData;
        std::vector<unsigned char> newRoadData;
        unsigned long gameObjectId;
    };

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    class PlatformModifyUndoCommand : public ICommand
    {
    public:
        PlatformModifyUndoCommand(const std::vector<unsigned char>& oldPlatformData, const std::vector<unsigned char>& newPlatformData, unsigned long gameObjectId, bool isAdditional = false) :
            oldPlatformData(oldPlatformData),
            newPlatformData(newPlatformData),
            gameObjectId(gameObjectId)
        {
            this->isAdditional = isAdditional;
        }

        virtual void undo(void) override
        {
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectId);

            if (nullptr == gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlatformModifyUndoCommand] undo: GameObject not found (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            auto PlatformComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PlatformComponentBase>());

            if (nullptr == PlatformComponentBase)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlatformModifyUndoCommand] undo: PlatformComponentBase not found");
                return;
            }

            PlatformComponentBase->setPlatformData(this->oldPlatformData);

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

        virtual void redo(void) override
        {
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectId);

            if (nullptr == gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlatformModifyUndoCommand] redo: GameObject not found (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            auto PlatformComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PlatformComponentBase>());

            if (nullptr == PlatformComponentBase)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlatformModifyUndoCommand] redo: PlatformComponentBase not found");
                return;
            }

            PlatformComponentBase->setPlatformData(this->newPlatformData);

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

    private:
        std::vector<unsigned char> oldPlatformData;
        std::vector<unsigned char> newPlatformData;
        unsigned long gameObjectId;
    };

    class BoundaryModifyUndoCommand : public ICommand
    {
    public:
        BoundaryModifyUndoCommand(const std::vector<unsigned char>& oldBoundaryData, const std::vector<unsigned char>& newBoundaryData, unsigned long gameObjectId, bool isAdditional = false) :
            oldBoundaryData(oldBoundaryData),
            newBoundaryData(newBoundaryData),
            gameObjectId(gameObjectId)
        {
            this->isAdditional = isAdditional;
        }

        virtual void undo(void) override
        {
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectId);

            if (nullptr == gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[BoundaryModifyUndoCommand] undo: GameObject not found (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            // Resolved through PlatformComponentBase on purpose: ProceduralPlatformBoundaryComponent
            // lives in a plugin and its concrete type is not visible here. setPlatformData is exactly
            // the data-level interface that base class exists to provide.
            auto platformComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PlatformComponentBase>());

            if (nullptr == platformComponentBase)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[BoundaryModifyUndoCommand] undo: PlatformComponentBase not found");
                return;
            }

            platformComponentBase->setPlatformData(this->oldBoundaryData);

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

        virtual void redo(void) override
        {
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectId);

            if (nullptr == gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[BoundaryModifyUndoCommand] redo: GameObject not found (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            auto platformComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PlatformComponentBase>());

            if (nullptr == platformComponentBase)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[BoundaryModifyUndoCommand] redo: PlatformComponentBase not found");
                return;
            }

            platformComponentBase->setPlatformData(this->newBoundaryData);

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

    private:
        std::vector<unsigned char> oldBoundaryData;
        std::vector<unsigned char> newBoundaryData;
        unsigned long gameObjectId;
    };

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class WallModifyUndoCommand : public ICommand
    {
    public:
        WallModifyUndoCommand(const std::vector<unsigned char>& oldWallData, const std::vector<unsigned char>& newWallData, unsigned long gameObjectId, bool isAdditional = false) :
            oldWallData(oldWallData),
            newWallData(newWallData),
            gameObjectId(gameObjectId)
        {
            this->isAdditional = isAdditional;
        }

        virtual void undo(void) override
        {
            // Look up the component fresh each time
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectId);

            if (nullptr == gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WallModifyUndoCommand] undo: GameObject not found (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            auto wallComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::WallComponentBase>());

            if (nullptr == wallComponentBase)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WallModifyUndoCommand] undo: WallComponentBase not found");
                return;
            }

            wallComponentBase->setWallData(this->oldWallData);

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

        virtual void redo(void) override
        {
            // Look up the component fresh each time
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectId);

            if (nullptr == gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WallModifyUndoCommand] redo: GameObject not found (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            auto wallComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::WallComponentBase>());

            if (nullptr == wallComponentBase)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WallModifyUndoCommand] redo: WallComponentBase not found");
                return;
            }

            wallComponentBase->setWallData(this->newWallData);

            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
        }

    private:
        std::vector<unsigned char> oldWallData;
        std::vector<unsigned char> newWallData;
        unsigned long gameObjectId;
    };

    //////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class MeshEditUndoCommand : public ICommand
    {
    public:
        MeshEditUndoCommand(const std::vector<unsigned char>& oldData, const std::vector<unsigned char>& newData, unsigned long gameObjectId) : oldData(oldData), newData(newData), gameObjectId(gameObjectId)
        {
        }

        void applyData(const std::vector<unsigned char>& data)
        {
            // Look up the component fresh each time
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectId);

            if (nullptr == gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WallModifyUndoCommand] redo: GameObject not found (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            auto meshEditComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::MeshEditComponentBase>());

            if (nullptr == meshEditComponentBase)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[MeshEditModifyUndoCommand] redo: MeshEditComponentBase not found");
                return;
            }

            meshEditComponentBase->setMeshData(data);
        }

        virtual void undo() override
        {
            this->applyData(this->oldData);
        }
        virtual void redo() override
        {
            this->applyData(this->newData);
        }

    private:
        std::vector<unsigned char> oldData, newData;
        unsigned long gameObjectId;
    };

    //////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class PlanetTerraModifyUndoCommand : public ICommand
    {
    public:
        PlanetTerraModifyUndoCommand(const std::vector<unsigned char>& oldData, const std::vector<unsigned char>& newData, unsigned long gameObjectId) : oldData(oldData), newData(newData), gameObjectId(gameObjectId)
        {
        }

        void applyData(const std::vector<unsigned char>& data)
        {
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectId);

            if (nullptr == gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetTerraModifyUndoCommand] applyData: GameObject not found (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            auto planetTerraComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PlanetTerraComponentBase>());

            if (nullptr == planetTerraComponentBase)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetTerraModifyUndoCommand] applyData: PlanetTerraComponentBase not found on GameObject (ID: " + Ogre::StringConverter::toString(this->gameObjectId) + ")");
                return;
            }

            planetTerraComponentBase->setPlanetData(data);
        }

        virtual void undo() override
        {
            this->applyData(this->oldData);
        }

        virtual void redo() override
        {
            this->applyData(this->newData);
        }

    private:
        std::vector<unsigned char> oldData;
        std::vector<unsigned char> newData;
        unsigned long gameObjectId;
    };

    //////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    EditorManager::EditorManager() :
        sceneManager(nullptr),
        camera(nullptr),
        mouseButtonId(OIS::MB_Left),
        gizmo(nullptr),
        viewportGrid(nullptr),
        selectionManager(nullptr),
        placeNode(nullptr),
        tempPlaceMovableNode(nullptr),
        tempPlaceMovableObject(nullptr),
        gizmoQuery(nullptr),
        placeObjectQuery(nullptr),
        toBePlacedObjectQuery(nullptr),
        isGizmoMoving(false),
        mouseIdPressed(false),
        manipulationMode(EDITOR_NO_MODE),
        placeMode(EDITOR_PLACE_MODE_STACK),
        translateMode(EDITOR_TRANSLATE_MODE_NORMAL),
        cameraView(EDITOR_CAMERA_VIEW_FRONT),
        hitPoint(Ogre::Vector3::ZERO),
        oldHitPoint(Ogre::Vector3::ZERO),
        gridStep(0.0f),
        cumulatedPlaceNodeTranslationDistance(0.0f),
        startHitPoint(Ogre::Vector3::ZERO),
        translateStartPoint(Ogre::Vector3::ZERO),
        rotateStartOrientation(Ogre::Quaternion::IDENTITY),
        rotateStartOrientationGizmoX(Ogre::Quaternion::IDENTITY),
        rotateStartOrientationGizmoY(Ogre::Quaternion::IDENTITY),
        rotateStartOrientationGizmoZ(Ogre::Quaternion::IDENTITY),
        oldGizmoOrientation(Ogre::Quaternion::IDENTITY),
        absoluteAngle(0.0f),
        stepAngleDelta(0.0f),
        useUndoRedoForPicker(true),
        movePicker(nullptr),
        movePicker2(nullptr),
        timeSinceLastUpdate(1.0f),
        currentPlaceType(NOWA::NONE),
        currentDescriptorId(0),
        pickForce(20.0f),
        constraintAxis(Ogre::Vector3::ZERO),
        isInSimulation(false),
        rotateFactor(0.0f),
        terraComponent(nullptr),
        boundingBoxSize(Ogre::Vector3::ZERO)
    {
    }

    EditorManager::~EditorManager()
    {
        // Remove event listeners (safe)
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &EditorManager::handleTerraModifyEnd), EventDataTerraModifyEnd::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &EditorManager::handleTerraPaintEnd), EventDataTerraPaintEnd::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &EditorManager::handleRoadModifyEnd), EventDataRoadModifyEnd::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &EditorManager::handlePlatformModifyEnd), EventDataPlatformModifyEnd::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &EditorManager::handleBoundaryModifyEnd), EventDataBoundaryModifyEnd::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &EditorManager::handleWallModifyEnd), EventDataWallModifyEnd::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &EditorManager::handleMeshEditModifyEnd), EventDataMeshEditModifyEnd::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &EditorManager::handlePlanetTerraModifyEnd), EventDataPlanetTerraModifyEnd::getStaticEventType());

        if (nullptr != this->gizmo)
        {
            delete this->gizmo;
            this->gizmo = nullptr;
        }

        if (nullptr != this->viewportGrid)
        {
            delete this->viewportGrid;
            this->viewportGrid = nullptr;
        }

        if (nullptr != this->selectionManager)
        {
            delete this->selectionManager;
            this->selectionManager = nullptr;
        }

        // SceneNode: defer destruction safely via ENQUEUE_DESTROY_COMMAND
        if (this->placeNode != nullptr)
        {
            auto sceneManager = this->sceneManager;
            auto placeNodeToDestroy = this->placeNode;

            NOWA::GraphicsModule::getInstance()->removeTrackedNode(placeNodeToDestroy);

            NOWA::GraphicsModule::getInstance()->enqueueAndWait(
                [sceneManager, placeNodeToDestroy]()
                {
                    sceneManager->destroySceneNode(placeNodeToDestroy);
                },
                "Destroy placeNode");

            this->placeNode = nullptr;
        }

        // This must be fixed as well if it touches scene nodes
        this->destroyTempPlaceMovableObjectNode();

        if (nullptr != this->movePicker)
        {
            delete this->movePicker;
            this->movePicker = nullptr;
        }

        if (nullptr != this->movePicker2)
        {
            delete this->movePicker2;
            this->movePicker2 = nullptr;
        }

        // Destroy scene queries safely via render thread
        if (nullptr != this->gizmoQuery)
        {
            auto query = this->gizmoQuery;
            auto sceneManager = this->sceneManager;

            NOWA::GraphicsModule::getInstance()->enqueueAndWait(
                [sceneManager, query]()
                {
                    sceneManager->destroyQuery(query);
                },
                "Destroy gizmoQuery");
            this->gizmoQuery = nullptr;
        }
        if (this->placeObjectQuery)
        {
            auto query = this->placeObjectQuery;
            auto sceneManager = this->sceneManager;

            NOWA::GraphicsModule::getInstance()->enqueueAndWait(
                [sceneManager, query]()
                {
                    sceneManager->destroyQuery(query);
                },
                "Destroy placeObjectQuery");

            this->placeObjectQuery = nullptr;
        }
        if (this->toBePlacedObjectQuery)
        {
            auto query = this->toBePlacedObjectQuery;
            auto sceneManager = this->sceneManager;

            NOWA::GraphicsModule::getInstance()->enqueueAndWait(
                [sceneManager, query]()
                {
                    sceneManager->destroyQuery(query);
                },
                "Destroy toBePlacedObjectQuery");

            this->toBePlacedObjectQuery = nullptr;
        }

        // TerraComponent pointer nulling is fine
        this->terraComponent = nullptr;
    }

    void EditorManager::init(Ogre::SceneManager* sceneManager, Ogre::Camera* camera, const Ogre::String& categories, OIS::MouseButtonID mouseButtonId, SelectionManager::ISelectionObserver* selectionObserver, Ogre::Real thickness,
        const Ogre::String& materialNameX, const Ogre::String& materialNameY, const Ogre::String& materialNameZ, const Ogre::String& materialNameHighlight, const Ogre::String& materialNameSelection)
    {
        this->sceneManager = sceneManager;
        this->camera = camera;
        this->mouseButtonId = mouseButtonId;

        AppStateManager::getSingletonPtr()->getGameObjectController()->registerCategory("Default");
        AppStateManager::getSingletonPtr()->getGameObjectController()->registerRenderCategory("All");

        this->gizmo = new Gizmo();
        this->gizmo->init(this->sceneManager, this->camera, thickness, materialNameX, materialNameY, materialNameZ, materialNameHighlight);

        this->gizmoQuery = this->sceneManager->createRayQuery(Ogre::Ray(), GameObjectController::ALL_CATEGORIES_ID);
        this->gizmoQuery->setSortByDistance(true);

        // Generate query for place object (stack mode) for all kinds of categories
        this->placeObjectQuery = this->sceneManager->createRayQuery(Ogre::Ray(), GameObjectController::ALL_CATEGORIES_ID);
        this->placeObjectQuery->setSortByDistance(true);

        this->toBePlacedObjectQuery = this->sceneManager->createRayQuery(Ogre::Ray(), AppStateManager::getSingletonPtr()->getGameObjectController()->getCategoryId("Default"));
        this->toBePlacedObjectQuery->setSortByDistance(true);

        this->selectionManager = new SelectionManager();
        this->placeNode = this->sceneManager->getRootSceneNode()->createChildSceneNode(Ogre::SCENE_DYNAMIC, Ogre::Vector3(0.0f, 20.0f, 0.0f));
        this->placeNode->setName("PlaceNode");
        this->placeNode->setVisible(false);

        this->selectionManager->init(this->sceneManager, this->camera, categories, mouseButtonId, selectionObserver, materialNameSelection);

        this->viewportGrid = new ViewportGrid(this->sceneManager, this->camera);
        this->viewportGrid->setEnabled(false);

        this->movePicker = new KinematicPicker();
        this->movePicker->init(this->sceneManager, this->camera, 100, NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(categories));

        this->movePicker2 = new Picker();
        this->movePicker2->init(this->sceneManager, this->camera, 100, NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(categories), true);

        // Grid1: http://www.ogre3d.org/tikiwiki/tiki-index.php?page=Peter%27s+Grid+System&highlight=material
        // Grid2: http://www.ogre3d.org/tikiwiki/EditorGridSystem
        // Imgizmo video: https://github.com/CedricGuillemet/ImGuizmo
        // arc formula: https://www.allegro.cc/forums/thread/594175/713916

        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &EditorManager::handleTerraModifyEnd), EventDataTerraModifyEnd::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &EditorManager::handleTerraPaintEnd), EventDataTerraPaintEnd::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &EditorManager::handleRoadModifyEnd), EventDataRoadModifyEnd::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &EditorManager::handlePlatformModifyEnd), EventDataPlatformModifyEnd::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &EditorManager::handleBoundaryModifyEnd), EventDataBoundaryModifyEnd::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &EditorManager::handleWallModifyEnd), EventDataWallModifyEnd::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &EditorManager::handleMeshEditModifyEnd), EventDataMeshEditModifyEnd::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &EditorManager::handlePlanetTerraModifyEnd), EventDataPlanetTerraModifyEnd::getStaticEventType());
    }

    bool EditorManager::handleKeyPress(const OIS::KeyEvent& keyEventRef)
    {
        bool handled = false;
        // Do not set to grid mode if user does some clipboard operation
        if (GetAsyncKeyState(VK_LMENU))
        {
            // hier merken welche gridstep zuletzt eingestellt war
            if (EDITOR_ROTATE_MODE1 == this->manipulationMode || EDITOR_ROTATE_MODE2 == this->manipulationMode)
            {
                this->gridStep = 5.0f;
            }
            else
            {
                this->gridStep = 1.0f;
            }
            // this->viewportGrid->setPerspectiveSize(this->gridStep);
            handled = true;
        }
        else if (OIS::KC_ESCAPE == keyEventRef.key)
        {
            // When pressing escape set the place entity visible false or hide the gizmo
            if (EDITOR_PLACE_MODE == this->manipulationMode)
            {
                handled = true;
                this->deactivatePlaceMode();
                this->manipulationMode = EDITOR_SELECT_MODE;
            }
            else if (EDITOR_TRANSLATE_MODE == this->manipulationMode || EDITOR_ROTATE_MODE1 == this->manipulationMode || EDITOR_ROTATE_MODE2 == this->manipulationMode || EDITOR_SCALE_MODE == this->manipulationMode)
            {
                handled = true;
                this->manipulationMode = EDITOR_SELECT_MODE;
                this->gizmo->setEnabled(false);
                // Here send event, that select mode is active! Create just one event with the mode! to handle all other checks to
            }
            boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(this->manipulationMode));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);
        }

        if (false == this->isInSimulation)
        {
            this->selectionManager->handleKeyPress(keyEventRef);
        }

        return handled;
    }

    void EditorManager::handleKeyRelease(const OIS::KeyEvent& keyEventRef)
    {
        if (false == this->isInSimulation)
        {
            this->selectionManager->handleKeyRelease(keyEventRef);
        }
        this->gridStep = 0.0f;
    }

    void EditorManager::handleMouseMove(const OIS::MouseEvent& evt)
    {
        if (nullptr == this->camera->getSceneManager())
        {
            return;
        }

        this->selectionManager->isSelecting = false;

        Ogre::Real x = 0.0f;
        Ogre::Real y = 0.0f;
        MathHelper::getInstance()->mouseToViewPort(evt.state.X.abs, evt.state.Y.abs, x, y, Core::getSingletonPtr()->getOgreRenderWindow());
        this->mouseHitRay = this->camera->getCameraToViewportRay(x, y);

        if (EDITOR_PLACE_MODE == this->manipulationMode)
        {
            // Mouse wheel rotates the object to be placed. Handled here per mouse event, not polled in update(): update runs on the logic thread
            // and read Z.rel of a mouse state, that the render thread captures several times per logic step, so wheel ticks got lost or counted twice.
            // With Ctrl or Shift the wheel is the camera speed (DesignState), so do not rotate then.
            if (0 != evt.state.Z.rel && 0 == GetAsyncKeyState(VK_LCONTROL) && 0 == GetAsyncKeyState(VK_LSHIFT))
            {
                this->rotatePlaceNode();
            }

            // Handle here, how to place objects. Also called for a wheel only event, so the rotation is visible at once, without moving the mouse
            this->movePlaceNode(this->mouseHitRay);
        }
        else
        {
            if (true == this->mouseIdPressed && EDITOR_SELECT_MODE <= this->manipulationMode && EDITOR_ROTATE_MODE2 >= this->manipulationMode && Gizmo::GIZMO_NONE == this->gizmo->getState() && false == this->isGizmoMoving &&
                EDITOR_PICKER_MODE != this->manipulationMode && false == this->isInSimulation)
            {
                this->selectionManager->handleMouseMove(evt);
            }

            // Select the gizmo arrow depending which the mouse hit
            if (EDITOR_SELECT_MODE < this->manipulationMode && EDITOR_ROTATE_MODE2 >= this->manipulationMode && false == this->selectionManager->getIsSelectingRectangle() && true == this->gizmo->isEnabled())
            {
                this->selectGizmo(evt, this->mouseHitRay);
            }

            // manipulate objects
            if (true == this->mouseIdPressed && EDITOR_PICKER_MODE == this->manipulationMode && false == this->selectionManager->getIsSelectingRectangle())
            {
                // if (this->getSelectionManager()->getSelectedGameObjects().size() == 1)
                {
                    // Only pull if its a kind of physics object
                    // auto physicsComponent = NOWA::makeStrongPtr(this->getSelectionManager()->getSelectedGameObjects().begin()->second.gameObject->getComponent<NOWA::PhysicsComponent>());
                    // if (nullptr != physicsComponent && physicsComponent->getBody() != nullptr)
                    {
                        this->pickForce = static_cast<int>(this->pickForce);
                        if (this->pickForce < 1.0f)
                        {
                            this->pickForce = 1.0f;
                        }
                        else if (this->pickForce > 50.0f)
                        {
                            this->pickForce = 50.0f;
                        }

                        if (GetAsyncKeyState(VK_LCONTROL))
                        {
                            NOWA::PhysicsComponent* component = this->movePicker2->grab(AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt(),
                                Ogre::Vector2(static_cast<Ogre::Real>(evt.state.X.abs), static_cast<Ogre::Real>(evt.state.Y.abs)), Core::getSingletonPtr()->getOgreRenderWindow(), this->pickForce);
                        }
                        else
                        {
                            NOWA::PhysicsComponent* component = this->movePicker->grab(AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt(),
                                Ogre::Vector2(static_cast<Ogre::Real>(evt.state.X.abs), static_cast<Ogre::Real>(evt.state.Y.abs)), Core::getSingletonPtr()->getOgreRenderWindow());
                        }
                    }
                }
            }
            else if (true == this->mouseIdPressed && Gizmo::GIZMO_NONE < this->gizmo->getState() && false == this->selectionManager->getIsSelectingRectangle() && EDITOR_SELECT_MODE < this->manipulationMode &&
                     EDITOR_ROTATE_MODE2 >= this->manipulationMode)
            {
                this->manipulateObjects(this->mouseHitRay);
            }
        }
    }

    void EditorManager::handleMousePress(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
    {
        Ogre::Real x = 0.0f;
        Ogre::Real y = 0.0f;
        MathHelper::getInstance()->mouseToViewPort(evt.state.X.abs, evt.state.Y.abs, x, y, Core::getSingletonPtr()->getOgreRenderWindow());

        this->mouseHitRay = this->camera->getCameraToViewportRay(x, y);

        if (id == this->mouseButtonId && EDITOR_PLACE_MODE == this->manipulationMode)
        {
            // Only do for the 3 first modes, because physical mode is created earlier
            if (nullptr != this->tempPlaceMovableObject && true == this->tempPlaceMovableObject->isAttached())
            {
                // 1. is the mesh name and the rest are the data block names
                std::vector<Ogre::String> meshData;

                Ogre::Item* tempItem = dynamic_cast<Ogre::Item*>(this->tempPlaceMovableObject);
                if (nullptr != tempItem)
                {
                    meshData.resize(1 + tempItem->getNumSubItems());
                    meshData[0] = tempItem->getMesh()->getName();
                    for (size_t i = 0; i < tempItem->getNumSubItems(); i++)
                    {
                        meshData[i + 1] = *tempItem->getSubItem(i)->getDatablock()->getNameStr();
                    }
                }

                // Due to threading necessary to call one last time if click happend, so the the go gets correct position.
                this->applyPlaceMovableTransform();

                this->rotateFactor = 0.0f;

                // Create GameObject etc. and push to undo stack
                this->sceneManipulationCommandModule.pushCommand(std::make_shared<AddGameObjectUndoCommand>(this->sceneManager, this->tempPlaceMovableNode, meshData, this->currentPlaceType, this->currentDescriptorId, this));

                NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
                {
                    this->placeNode->resetOrientation();
                };
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "placenode reset orientation1");

                // Regenerate categories
                boost::shared_ptr<EventDataGenerateCategories> eventDataGenerateCategories(new EventDataGenerateCategories());
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGenerateCategories);
            }
            else
            {
                // When group is placed, the group is cloned, so that it can be placed several times, until the user presses escape or chooses another manipulation mode
                if (this->groupGameObjectIds.size() > 0)
                {
                    // Due to threading necessary to call one last time if click happend, so that first go of group gets correct position.
                    this->applyGroupTransform();

                    std::vector<unsigned long> tempGameObjectGroup(this->groupGameObjectIds.size());
                    // Do not change to translate mode after clone (false parameter)
                    for (size_t i = 0; i < this->groupGameObjectIds.size(); i++)
                    {
                        tempGameObjectGroup[i] = std::get<0>(this->groupGameObjectIds[i]);
                    }

                    this->sceneManipulationCommandModule.pushCommand(std::make_shared<CloneGameObjectGroupUndoCommand>(this, tempGameObjectGroup));

                    // Regenerate categories
                    boost::shared_ptr<EventDataGenerateCategories> eventDataGenerateCategories(new EventDataGenerateCategories());
                    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGenerateCategories);
                }
            }
            this->gizmo->setEnabled(false);
        }
        else if (id == this->mouseButtonId && Gizmo::GIZMO_NONE == this->gizmo->getState() && this->manipulationMode >= EDITOR_SELECT_MODE && this->manipulationMode <= EDITOR_ROTATE_MODE2 && this->manipulationMode != EDITOR_PLACE_MODE)
        {
            if (false == this->isInSimulation)
            {
                this->selectionManager->handleMousePress(evt, id);
            }

            this->setGizmoToGameObjectsCenter();

            if (true == this->selectionManager->getSelectedGameObjects().empty())
            {
                this->viewportGrid->setPosition(Ogre::Vector3::ZERO);
                this->viewportGrid->setOrientation(Ogre::Quaternion::IDENTITY);
            }
            // Show and hide the gizmo
            if (this->manipulationMode >= EDITOR_TRANSLATE_MODE && false == this->selectionManager->getSelectedGameObjects().empty() && EDITOR_PICKER_MODE != this->manipulationMode)
            {
                this->gizmo->setEnabled(true);
            }
            else
            {
                this->gizmo->setEnabled(false);
            }

            this->mouseIdPressed = true;
        }

        if (id == this->mouseButtonId && EDITOR_PICKER_MODE == this->manipulationMode)
        {
            this->mouseIdPressed = true;
            this->gizmo->setEnabled(false);
            this->snapshotSelectedGameObjects();
        }
        // a gizmoState > 0 is always true!
        else if (id == this->mouseButtonId && EDITOR_SELECT_MODE < this->manipulationMode && EDITOR_ROTATE_MODE2 >= this->manipulationMode && Gizmo::GIZMO_NONE < this->gizmo->getState())
        {
            // Get the first ray hit
            this->getRayStartPoint(this->mouseHitRay);
            this->translateStartPoint = this->gizmo->getPosition();
            this->rotateStartOrientation = this->gizmo->getOrientation();

            this->snapshotSelectedGameObjects();

            // Free a stale interpolation slot of non physics game objects, else the drag snaps back each frame, see releaseStaleNodeSlot
            if (false == this->isInSimulation)
            {
                for (const auto& entry : this->selectionManager->getSelectedGameObjects())
                {
                    releaseStaleNodeSlot(entry.second.gameObject);
                }
            }

            this->rotateStartOrientationGizmoX = this->gizmo->getArrowNodeX()->_getDerivedOrientationUpdated();
            this->rotateStartOrientationGizmoY = this->gizmo->getArrowNodeY()->_getDerivedOrientationUpdated();
            this->rotateStartOrientationGizmoZ = this->gizmo->getArrowNodeZ()->_getDerivedOrientationUpdated();
            this->startHitPoint = this->oldHitPoint;
            this->mouseIdPressed = true;
        }
        else if (id == this->mouseButtonId && (EDITOR_TERRAIN_MODIFY_MODE == this->manipulationMode || EDITOR_TERRAIN_SMOOTH_MODE == this->manipulationMode || EDITOR_TERRAIN_PAINT_MODE == this->manipulationMode))
        {
            this->gizmo->setEnabled(false);
            this->mouseIdPressed = true;
            if (nullptr != this->terraComponent)
            {
                auto hitData = this->terraComponent->checkRayIntersect(this->mouseHitRay);
                if (true == std::get<0>(hitData))
                {
                    if (EDITOR_TERRAIN_MODIFY_MODE == this->manipulationMode)
                    {
                        this->terraComponent->modifyTerrainStart(std::get<1>(hitData), this->terraComponent->getStrength());
                    }
                    else if (EDITOR_TERRAIN_SMOOTH_MODE == this->manipulationMode)
                    {
                        this->terraComponent->smoothTerrainStart(std::get<1>(hitData), this->terraComponent->getStrength());
                    }
                    else if (EDITOR_TERRAIN_PAINT_MODE == this->manipulationMode)
                    {
                        this->terraComponent->paintTerrainStart(std::get<1>(hitData), this->terraComponent->getBrushIntensity(), this->terraComponent->getImageLayerId());
                    }
                }
            }
        }

        if (EDITOR_ROTATE_MODE1 == this->manipulationMode || EDITOR_ROTATE_MODE2 == this->manipulationMode)
        {
            this->gizmo->setSphereEnabled(false);
        }

        if (this->gizmo->isEnabled())
        {
            this->selectGizmo(evt, this->mouseHitRay);
        }

        if (EDITOR_PLACE_MODE != this->manipulationMode)
        {
            if (nullptr != this->tempPlaceMovableObject && true == this->tempPlaceMovableObject->isAttached())
            {
                this->destroyTempPlaceMovableObjectNode();
                this->placeNode->setVisible(false);
                this->currentPlaceType = NOWA::NONE;
                this->currentDescriptorId = 0;
            }
        }
    }

    void EditorManager::handleMouseRelease(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
    {
        bool objectsTransformed = false;

        if (id == this->mouseButtonId)
        {
            this->mouseIdPressed = false;
        }

        if (id == this->mouseButtonId && (EDITOR_TERRAIN_MODIFY_MODE == this->manipulationMode || EDITOR_TERRAIN_SMOOTH_MODE == this->manipulationMode || EDITOR_TERRAIN_PAINT_MODE == this->manipulationMode))
        {
            if (nullptr != this->terraComponent)
            {
                if (EDITOR_TERRAIN_MODIFY_MODE == this->manipulationMode)
                {
                    auto&& heightData = this->terraComponent->modifyTerrainFinished();
                    this->snapshotTerraHeightMap(heightData.first, heightData.second, this->terraComponent->getOwner()->getId());
                }
                else if (EDITOR_TERRAIN_SMOOTH_MODE == this->manipulationMode)
                {
                    auto&& heightData = this->terraComponent->smoothTerrainFinished();
                    this->snapshotTerraHeightMap(heightData.first, heightData.second, this->terraComponent->getOwner()->getId());
                }
                else if (EDITOR_TERRAIN_PAINT_MODE == this->manipulationMode)
                {
                    auto&& blendWeightData = this->terraComponent->paintTerrainFinished();
                    this->snapshotTerraBlendMap(blendWeightData.first, blendWeightData.second, this->terraComponent->getOwner()->getId());
                }
            }
        }

        if (id == this->mouseButtonId && true == this->selectionManager->getIsSelectingRectangle())
        {
            if (false == this->isInSimulation)
            {
                this->selectionManager->handleMouseRelease(evt, id);
            }

            // Show and hide the gizmo
            if (EDITOR_TRANSLATE_MODE <= this->manipulationMode && false == this->selectionManager->getSelectedGameObjects().empty())
            {
                this->gizmo->setEnabled(true);
            }
            else
            {
                this->gizmo->setEnabled(false);
            }
            // Calculate the center to put the gizmo there
            this->gizmo->setPosition(this->calculateCenter());
        }

        /*if (true == this->selectionManager->getIsSelecting())
            this->applySelectedObjectsStartOrientation();*/

        if (EDITOR_PICKER_MODE == this->manipulationMode)
        {
            this->movePicker->release();
            this->movePicker2->release();
            if (true == useUndoRedoForPicker)
            {
                // Work with ids instead of pointers for undo/redo, because pointer may become invalid when deleted via undo/redo
                std::vector<unsigned long> gameObjectIds = this->getSelectedGameObjectIds();
                if (gameObjectIds.size() > 0)
                {
                    this->sceneManipulationCommandModule.pushCommand(std::make_shared<GameObjectManipulationUndoCommand>(this->oldGameObjectDataList, gameObjectIds));
                }
            }
        }

        if (id == this->mouseButtonId && true == this->isGizmoMoving)
        {
            if (EDITOR_SELECT_MODE <= this->manipulationMode && EDITOR_ROTATE_MODE2 >= this->manipulationMode && false == this->selectionManager->getSelectedGameObjects().empty())
            {
                std::vector<unsigned long> gameObjectIds = this->getSelectedGameObjectIds();
                if (gameObjectIds.size() > 0)
                {
                    this->sceneManipulationCommandModule.pushCommand(std::make_shared<GameObjectManipulationUndoCommand>(this->oldGameObjectDataList, gameObjectIds));
                    // Sent event that scene has been modified
                    boost::shared_ptr<NOWA::EventDataSceneModified> eventDataSceneModified(new NOWA::EventDataSceneModified());
                    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataSceneModified);
                }
            }

            if (EDITOR_TRANSLATE_MODE == this->manipulationMode)
            {
                // Sents event that translation for the given selected game objects is finished
                for (auto it = this->getSelectionManager()->getSelectedGameObjects().begin(); it != this->getSelectionManager()->getSelectedGameObjects().end(); ++it)
                {
                    boost::shared_ptr<NOWA::EventDataTranslateFinished> eventDataTranslateFinished(new NOWA::EventDataTranslateFinished(it->second.gameObject->getId(), it->second.gameObject->getPosition()));
                    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataTranslateFinished);
                }
                this->gizmo->setPosition(this->calculateCenter());
                this->gizmo->hideLine();
                objectsTransformed = true;
            }
            if (EDITOR_SCALE_MODE == this->manipulationMode)
            {
                this->gizmo->hideLine();
                objectsTransformed = true;
            }
            else if (EDITOR_ROTATE_MODE1 == this->manipulationMode || EDITOR_ROTATE_MODE2 == this->manipulationMode)
            {
                // Sents event that rotation for the given selected game objects is finished
                for (auto it = this->getSelectionManager()->getSelectedGameObjects().begin(); it != this->getSelectionManager()->getSelectedGameObjects().end(); ++it)
                {
                    boost::shared_ptr<NOWA::EventDataRotateFinished> eventDataRotateFinished(new NOWA::EventDataRotateFinished(it->second.gameObject->getId(), it->second.gameObject->getOrientation()));
                    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRotateFinished);
                }
                // Attention: in vwe objects are somehow rotated here!?
                this->gizmo->hideCircle();
                this->absoluteAngle = 0.0f;
                this->stepAngleDelta = 0.0f;
                objectsTransformed = true;
            }
        }

        if (true == objectsTransformed)
        {
            std::vector<unsigned long> gameObjectIds = this->getSelectedGameObjectIds();
            if (gameObjectIds.size() > 0)
            {
                for (size_t i = 0; i < gameObjectIds.size(); i++)
                {
                    GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(gameObjectIds[i]);
                    const auto navMeshComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NavMeshComponent>());
                    {
                        if (nullptr != navMeshComponent)
                        {
                            boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
                            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);
                        }
                    }
                }
            }
        }

        this->isGizmoMoving = false;
    }

    void EditorManager::filterCategories(Ogre::String& categories)
    {
        unsigned int generatedCategoryId = this->selectionManager->filterCategories(categories);

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, generatedCategoryId]()
        {
            this->movePicker->updateQueryMask(generatedCategoryId);
            this->movePicker2->updateQueryMask(generatedCategoryId);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "EditorManager::filterCategories");
    }

    void EditorManager::focusCameraGameObject(GameObject* gameObject)
    {
        if (nullptr != gameObject)
        {
            this->snapshotCameraTransform();

            // Get the bounding radius (scaled) and center
            Ogre::Real baseRadius = gameObject->getMovableObject()->getWorldAabbUpdated().getRadius();
            Ogre::Vector3 size = gameObject->getMovableObject()->getLocalAabb().getSize() * gameObject->getScale();

            // Calculate the factor based on the size of the mesh (with scaling)
            // The factor should decrease as the object grows larger, with limits of 1.0 to 2.0
            Ogre::Real factor = Ogre::Math::Clamp(2.0f - size.length() * 0.001f, 0.1f, 0.2f);

            // Calculate the adjusted distance
            Ogre::Real adjustedDistance = baseRadius * factor;

            // NOWA::GraphicsModule::getInstance()->setCameraPosition(this->camera, gameObject->getMovableObject()->getWorldAabbUpdated().mCenter + (this->camera->getOrientation() * Ogre::Vector3(0, 0, adjustedDistance)));

            NOWA::GraphicsModule::getInstance()->updateCameraPosition(this->camera, gameObject->getMovableObject()->getWorldAabbUpdated().mCenter + (this->camera->getOrientation() * Ogre::Vector3(0, 0, adjustedDistance)));

            NOWA::GraphicsModule::RenderCommand renderCommand = [this, gameObject]()
            {
                // Look at the center of the game object
                this->camera->lookAt(gameObject->getPosition());
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "EditorManager::focusCameraGameObject");
        }
    }

    void EditorManager::selectGizmo(const OIS::MouseEvent& evt, const Ogre::Ray& hitRay)
    {
        if (false == this->isGizmoMoving)
        {
            int mX = evt.state.X.abs;
            int mY = evt.state.Y.abs;

            NOWA::GraphicsModule::RenderCommand renderCommand = [this, mX, mY, hitRay]()
            {
                Ogre::Item* gizmoItem = nullptr;
                Ogre::Vector3 result = Ogre::Vector3::ZERO;
                Ogre::Real closestDistance = 0.0f;
                Ogre::Vector3 normal = Ogre::Vector3::ZERO;

                // Check if there is an hit with an polygon of an item
                if (MathHelper::getInstance()->getRaycastFromPoint(mX, mY, this->camera, Core::getSingletonPtr()->getOgreRenderWindow(), this->gizmoQuery, result, (size_t&)gizmoItem, closestDistance, normal, nullptr, true))
                {
                    Ogre::Vector3 gizmoPosition = this->gizmo->getSelectedNode()->_getDerivedPositionUpdated();

                    Ogre::Vector3 gizmoDirectionX = this->gizmo->getSelectedNode()->_getDerivedOrientationUpdated().xAxis();
                    Ogre::Vector3 gizmoDirectionY = this->gizmo->getSelectedNode()->_getDerivedOrientationUpdated().yAxis();
                    Ogre::Vector3 gizmoDirectionZ = this->gizmo->getSelectedNode()->_getDerivedOrientationUpdated().zAxis();

                    this->gizmo->redefineFirstPlane(gizmoDirectionX, gizmoPosition);
                    this->gizmo->redefineSecondPlane(gizmoDirectionY, gizmoPosition);
                    this->gizmo->redefineThirdPlane(gizmoDirectionZ, gizmoPosition);

                    Ogre::Real vX = this->gizmo->getFirstPlane().projectVector(hitRay.getDirection()).length();
                    Ogre::Real vY = this->gizmo->getSecondPlane().projectVector(hitRay.getDirection()).length();
                    Ogre::Real vZ = this->gizmo->getThirdPlane().projectVector(hitRay.getDirection()).length();

                    if (this->gizmo->getArrowItemX() == gizmoItem)
                    {
                        // http://www.ogre3d.org/forums/viewtopic.php?f=2&t=41739

                        // Change the color of the arrow, when the user hovers over it
                        this->gizmo->highlightXArrow();
                        vX = 10000.0f;

                        if (EDITOR_ROTATE_MODE1 == this->manipulationMode || EDITOR_ROTATE_MODE2 == this->manipulationMode)
                        {
                            this->resultPlane.redefine(gizmoDirectionY, this->gizmo->getPosition());
                        }
                    }
                    else if (this->gizmo->getArrowItemY() == gizmoItem)
                    {
                        this->gizmo->highlightYArrow();
                        vY = 10000.0f;
                        if (EDITOR_ROTATE_MODE1 == this->manipulationMode || EDITOR_ROTATE_MODE2 == this->manipulationMode)
                        {
                            this->resultPlane.redefine(gizmoDirectionZ, this->gizmo->getPosition());
                        }
                    }
                    else if (this->gizmo->getArrowItemZ() == gizmoItem)
                    {
                        this->gizmo->highlightZArrow();
                        vZ = 10000.0f;
                        if (EDITOR_ROTATE_MODE1 == this->manipulationMode || EDITOR_ROTATE_MODE2 == this->manipulationMode)
                        {
                            this->resultPlane.redefine(gizmoDirectionX, this->gizmo->getPosition());
                        }
                    }
                    else if (this->gizmo->getSphereItem() == gizmoItem && EDITOR_ROTATE_MODE1 != this->manipulationMode && EDITOR_ROTATE_MODE2 != this->manipulationMode)
                    {
                        this->gizmo->highlightSphere();

                        this->resultPlane.redefine(this->camera->getDerivedDirection(), gizmoPosition);
                        return;
                    }
                    else
                    {
                        this->gizmo->unHighlightGizmo();

                        Ogre::Vector3 cameraBack = this->camera->getDerivedDirection();
                        cameraBack = -cameraBack;
                        this->resultPlane.redefine(cameraBack, gizmoPosition);
                        return;
                    }

                    if (EDITOR_ROTATE_MODE1 != this->manipulationMode && EDITOR_ROTATE_MODE2 != this->manipulationMode)
                    {
                        if (vX < vY && vX < vZ)
                        {
                            this->resultPlane = this->gizmo->getFirstPlane();
                        }
                        else
                        {
                            if (vY < vX && vY < vZ)
                            {
                                this->resultPlane = this->gizmo->getSecondPlane();
                            }
                            else
                            {
                                this->resultPlane = this->gizmo->getThirdPlane();
                            }
                        }
                    }
                }
                else
                {
                    this->gizmo->unHighlightGizmo();
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "EditorManager::selectGizmo");
        }
    }

    bool EditorManager::getRayHitPoint(const Ogre::Ray& hitRay)
    {
        std::pair<bool, Ogre::Real> intersectPoint1 = hitRay.intersects(this->resultPlane);

        if (intersectPoint1.first)
        {
            this->hitPoint = hitRay.getPoint(intersectPoint1.second);

            if (this->constraintAxis.x != 0.0f)
            {
                this->hitPoint = Ogre::Vector3(this->constraintAxis.x, this->hitPoint.y, this->hitPoint.z);
            }
            if (this->constraintAxis.y != 0.0f)
            {
                this->hitPoint = Ogre::Vector3(this->hitPoint.x, this->constraintAxis.y, this->hitPoint.z);
            }
            if (this->constraintAxis.z != 0.0f)
            {
                this->hitPoint = Ogre::Vector3(this->hitPoint.x, this->hitPoint.y, this->constraintAxis.z);
            }

            return true;
        }
        return false;
    }

    void EditorManager::manipulateObjects(const Ogre::Ray& hitRay)
    {
        if (this->getRayHitPoint(hitRay))
        {
            Ogre::Vector3 unitScale = Ogre::Vector3::ZERO;
            // http://www.ogre3d.org/forums/viewtopic.php?f=25&t=83011
            // http://www.ogre3d.org/forums/viewtopic.php?f=2&t=41739

            // http://www.ogre3d.org/tikiwiki/tiki-index.php?page=Pick+Drag+Drop&structure=Cookbook
            // Important!!!! http://www.ogre3d.org/forums/viewtopic.php?f=5&t=58572

            if (EDITOR_ROTATE_MODE1 != this->manipulationMode && EDITOR_ROTATE_MODE2 != this->manipulationMode)
            {
                Ogre::Vector3 gizmoDirectionX = Ogre::Vector3::ZERO;
                Ogre::Vector3 gizmoDirectionY = Ogre::Vector3::ZERO;
                Ogre::Vector3 gizmoDirectionZ = Ogre::Vector3::ZERO;

                switch (this->gizmo->getState())
                {
                case Gizmo::GIZMO_ARROW_X:
                {
                    gizmoDirectionX = this->gizmo->getSelectedNode()->_getDerivedOrientationUpdated().xAxis();
                    break;
                }
                case Gizmo::GIZMO_ARROW_Y:
                {
                    gizmoDirectionY = this->gizmo->getSelectedNode()->_getDerivedOrientationUpdated().yAxis();
                    break;
                }
                case Gizmo::GIZMO_ARROW_Z:
                {
                    gizmoDirectionZ = this->gizmo->getSelectedNode()->_getDerivedOrientationUpdated().zAxis();
                    break;
                }
                case Gizmo::GIZMO_SPHERE:
                {
                    gizmoDirectionX = this->gizmo->getSelectedNode()->_getDerivedOrientationUpdated().xAxis();
                    gizmoDirectionY = this->gizmo->getSelectedNode()->_getDerivedOrientationUpdated().yAxis();
                    gizmoDirectionZ = this->gizmo->getSelectedNode()->_getDerivedOrientationUpdated().zAxis();
                    break;
                }
                }

                // use dot product because it will go from 0 to 180, so there is when e.g. rotation x about 180 degree
                // its still possible to move the arrow x in the correct direction
                Ogre::Vector3 moveDirection = this->hitPoint - this->oldHitPoint;
                // dot product give the strength, so the corresponding gizmo direction is scaled by the strength, and the fine thing is
                // that when the x is rotated about 180, then vPos1 = -1, when 90 degree vPos1 = 0
                Ogre::Vector3 vPos1 = (gizmoDirectionX.dotProduct(moveDirection) * gizmoDirectionX);
                Ogre::Vector3 vPos2 = (gizmoDirectionY.dotProduct(moveDirection) * gizmoDirectionY);
                Ogre::Vector3 vPos3 = (gizmoDirectionZ.dotProduct(moveDirection) * gizmoDirectionZ);

                Ogre::Vector3 translateVector = vPos1 + vPos2 + vPos3;

                if (EDITOR_TRANSLATE_MODE == this->manipulationMode)
                {
                    this->moveObjects(translateVector);
                }
                else if (EDITOR_SCALE_MODE == this->manipulationMode)
                {
                    if (Gizmo::GIZMO_SPHERE == this->gizmo->getState())
                    {
                        unitScale = this->calculateUnitScaleFactor(translateVector);
                        this->scaleObjects(unitScale);
                    }
                    else
                    {
                        this->scaleObjects(translateVector);
                    }
                }
            }
            else
            {
                this->rotateObjects();
            }
        }
        // Actualize the hit point
        this->oldHitPoint = this->hitPoint;
    }

    Ogre::Vector3 EditorManager::getHitPointOnFloor(const Ogre::Ray& hitRay)
    {
        std::pair<bool, Ogre::Vector3> intersectPoint;
        Ogre::Vector3 internalHitPoint = Ogre::Vector3::ZERO;
        // Build an infinite invisible plane to get an touchresult of the ray
        Ogre::Plane plane(Ogre::Vector3::UNIT_Y, 0);

        if (this->constraintAxis.x != 0.0f)
        {
            plane = Ogre::Plane(Ogre::Vector3::UNIT_X, 0);
        }
        if (this->constraintAxis.z != 0.0f)
        {
            plane = Ogre::Plane(Ogre::Vector3::UNIT_Z, 0);
        }

        // Check the result
        intersectPoint = hitRay.intersects(plane);
        if (intersectPoint.first)
        {
            internalHitPoint.x = hitRay.getPoint(intersectPoint.second.x).x;
            internalHitPoint.y = hitRay.getPoint(intersectPoint.second.x).y;
            internalHitPoint.z = hitRay.getPoint(intersectPoint.second.z).z;
        }

        if (this->constraintAxis.x != 0.0f)
        {
            internalHitPoint = Ogre::Vector3(this->constraintAxis.x, internalHitPoint.y, internalHitPoint.z);
        }
        if (this->constraintAxis.y != 0.0f)
        {
            internalHitPoint = Ogre::Vector3(internalHitPoint.x, this->constraintAxis.y, internalHitPoint.z);
        }
        if (this->constraintAxis.z != 0.0f)
        {
            internalHitPoint = Ogre::Vector3(internalHitPoint.x, internalHitPoint.y, this->constraintAxis.z);
        }

        return internalHitPoint;
    }

    void EditorManager::movePlaceNode(const Ogre::Ray& hitRay)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, hitRay]()
        {
            Ogre::Vector3 internalHitPoint = Ogre::Vector3::ZERO;
            // this->placeNode->setPosition(Ogre::Vector3::ZERO);
            Ogre::MovableObject* hitMovableObject = nullptr;

            switch (this->placeMode)
            {
            case EDITOR_PLACE_MODE_NORMAL:
            {
                internalHitPoint = this->getHitPointOnFloor(hitRay);

                // Deterministic orientation: only the yaw of the mouse wheel (also 0 degree resets it)
                this->placeNode->setOrientation(Ogre::Quaternion(Ogre::Degree(this->rotateFactor), Ogre::Vector3::UNIT_Y));
                break;
            }
            case EDITOR_PLACE_MODE_STACK:
            {
                Ogre::Real closestDistance = 0.0f;
                Ogre::Vector3 normal = Ogre::Vector3::ZERO;

                // Check if there is an hit with an polygon of an entity and stack the to be placed object
                this->placeObjectQuery->setRay(hitRay);

                /*Ogre::Ray innerObjectHitPointRay = Ogre::Ray(Ogre::Vector3(this->placeNode->getPosition().x, this->placeNode->getPosition().y + 0.1f, this->placeNode->getPosition().z), this->camera->getDirection());
                this->toBePlacedObjectQuery->setRay(innerObjectHitPointRay);
                Ogre::Vector3 vertexPosOfInnerModel = Ogre::Vector3::ZERO;
                MathHelper::getInstance()->getRaycastFromPoint(this->toBePlacedObjectQuery, vertexPosOfInnerModel, (unsigned long&)tempEntity, closestDistance, normal);

                if (Ogre::Vector3::ZERO != vertexPosOfInnerModel)
                {
                    Ogre::Ray hitRay = Ogre::Ray(vertexPosOfInnerModel, this->camera->getDirection());
                    this->placeObjectQuery->setRay(hitRay);
                    MathHelper::getInstance()->getRaycastFromPoint(this->placeObjectQuery, internalHitPoint, (unsigned long&)tempEntity, closestDistance, normal, this->tempPlaceEntity);
                }
                else*/
                {
                    // Check whether to add just the temp place entity to excluded list, or the whole group
                    std::vector<Ogre::MovableObject*> excludeMovableObjects;
                    if (this->groupGameObjectIds.size() > 0)
                    {
                        for (size_t i = 0; i < this->groupGameObjectIds.size(); i++)
                        {
                            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(std::get<0>(this->groupGameObjectIds[i]));
                            excludeMovableObjects.emplace_back(gameObjectPtr->getMovableObject());
                        }
                    }
                    else if (nullptr != this->tempPlaceMovableObject)
                    {
                        excludeMovableObjects.emplace_back(this->tempPlaceMovableObject);
                    }
                    MathHelper::getInstance()->getRaycastFromPoint(this->placeObjectQuery, this->camera, internalHitPoint, (size_t&)hitMovableObject, closestDistance, normal, &excludeMovableObjects);
                }

                // If nothing to stack to, calc the hit point on floor plane
                if (nullptr == hitMovableObject)
                {
                    internalHitPoint = this->getHitPointOnFloor(hitRay);
                }

                // Deterministic orientation: only the yaw of the mouse wheel (also 0 degree resets it)
                this->placeNode->setOrientation(Ogre::Quaternion(Ogre::Degree(this->rotateFactor), Ogre::Vector3::UNIT_Y));
                break;
            }
            case EDITOR_PLACE_MODE_STACK_ORIENTATED:
            {
                Ogre::Real closestDistance = 0.0f;
                Ogre::Vector3 normal = Ogre::Vector3::ZERO;

                // Check if there is an hit with an polygon of an entity and stack the to be placed object and orientate the object
                this->placeObjectQuery->setRay(hitRay);

                // Check whether to add just the temp place entity to excluded list, or the whole group
                std::vector<Ogre::MovableObject*> excludeMovableObjects;
                if (this->groupGameObjectIds.size() > 0)
                {
                    for (size_t i = 0; i < this->groupGameObjectIds.size(); i++)
                    {
                        GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(std::get<0>(this->groupGameObjectIds[i]));
                        excludeMovableObjects.emplace_back(gameObjectPtr->getMovableObject());
                    }
                }
                else if (nullptr != this->tempPlaceMovableObject)
                {
                    excludeMovableObjects.emplace_back(this->tempPlaceMovableObject);
                }
                if (MathHelper::getInstance()->getRaycastFromPoint(this->placeObjectQuery, this->camera, internalHitPoint, (size_t&)hitMovableObject, closestDistance, normal, &excludeMovableObjects))
                {
                    // setDirection is INCREMENTAL —
                    // Ogre computes the shortest arc from the CURRENT direction of
                    // localDirectionVector to the target and multiplies it onto the
                    // EXISTING orientation, keeping the twist around the target
                    // axis.  Without a reset, the yaw applied below survives into
                    // the next mouseMove and gets applied AGAIN — the preview
                    // spins by rotateFactor per event.  Resetting first makes the
                    // result fully deterministic per frame:
                    //   orientation = shortestArc(-UNIT_Y -> normal) * yaw(rotateFactor)
                    this->placeNode->resetOrientation();
                    this->placeNode->setDirection(normal, Ogre::Node::TS_PARENT, Ogre::Vector3::NEGATIVE_UNIT_Y);
                    if (this->rotateFactor != 0.0f)
                    {
                        this->placeNode->rotate(Ogre::Vector3::UNIT_Y, Ogre::Degree(this->rotateFactor), Ogre::Node::TS_LOCAL);
                    }
                }
                else
                {
                    // Keep the user yaw when pointing
                    // at nothing (previously the nested render command reset the
                    // orientation one frame later and dropped the yaw entirely).
                    // We are already on the render thread here — direct calls,
                    // same as setDirection above.
                    this->placeNode->resetOrientation();
                    if (this->rotateFactor != 0.0f)
                    {
                        this->placeNode->rotate(Ogre::Vector3::UNIT_Y, Ogre::Degree(this->rotateFactor), Ogre::Node::TS_LOCAL);
                    }
                }

                // If nothing to stack to, calc the hit point on floor plane
                if (nullptr == hitMovableObject)
                {
                    internalHitPoint = this->getHitPointOnFloor(hitRay);
                }
                break;
            }
            }

            if (this->gridStep > 0.0f)
            {
                // Let the node follow the mouse step by step based on the gridsize
                if (nullptr != this->tempPlaceMovableObject)
                {
                    if (GetAsyncKeyState(VK_LMENU))
                    {
                        Ogre::Vector3 direction = (this->tempPlaceMovableNode->_getDerivedPositionUpdated() - internalHitPoint).normalisedCopy();

                        Ogre::Aabb boundingBox;
                        Ogre::Aabb box = this->tempPlaceMovableNode->getAttachedObject(0)->getLocalAabb();

                        Ogre::Vector3 newGridPoint = MathHelper::getInstance()->calculateGridTranslation(box.getSize() * this->gridStep, internalHitPoint, this->tempPlaceMovableNode->getAttachedObject(0));

                        if (this->constraintAxis.x != 0.0f)
                        {
                            newGridPoint = Ogre::Vector3(this->constraintAxis.x, newGridPoint.y, newGridPoint.z);
                        }
                        if (this->constraintAxis.y != 0.0f)
                        {
                            newGridPoint = Ogre::Vector3(newGridPoint.x, this->constraintAxis.y, newGridPoint.z);
                        }
                        if (this->constraintAxis.z != 0.0f)
                        {
                            newGridPoint = Ogre::Vector3(newGridPoint.x, newGridPoint.y, this->constraintAxis.z);
                        }

                        this->placeNode->setPosition(newGridPoint);
                    }
                    else
                    {
                        Ogre::Vector3 resultVector = MathHelper::getInstance()->calculateGridValue(this->gridStep, internalHitPoint);

                        if (this->constraintAxis.x != 0.0f)
                        {
                            resultVector = Ogre::Vector3(this->constraintAxis.x, resultVector.y, resultVector.z);
                        }
                        if (this->constraintAxis.y != 0.0f)
                        {
                            resultVector = Ogre::Vector3(resultVector.x, this->constraintAxis.y, resultVector.z);
                        }
                        if (this->constraintAxis.z != 0.0f)
                        {
                            resultVector = Ogre::Vector3(resultVector.x, resultVector.y, this->constraintAxis.z);
                        }
                        this->placeNode->_setDerivedPosition(resultVector);
                    }
                }
            }
            else
            {
                // Set the node to the mouse position
                if (this->constraintAxis.x != 0.0f)
                {
                    internalHitPoint = Ogre::Vector3(this->constraintAxis.x, internalHitPoint.y, internalHitPoint.z);
                }
                if (this->constraintAxis.y != 0.0f)
                {
                    internalHitPoint = Ogre::Vector3(internalHitPoint.x, this->constraintAxis.y, internalHitPoint.z);
                }
                if (this->constraintAxis.z != 0.0f)
                {
                    internalHitPoint = Ogre::Vector3(internalHitPoint.x, internalHitPoint.y, this->constraintAxis.z);
                }
                this->placeNode->_setDerivedPosition(internalHitPoint);
            }

            if (this->groupGameObjectIds.size() > 0)
            {
                this->applyGroupTransform();
            }
            else if (nullptr != this->tempPlaceMovableObject)
            {
                this->applyPlaceMovableTransform();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "EditorManager::movePlaceNode");
    }

    void EditorManager::rotatePlaceNode(void)
    {
        // Called per mouse event from handleMouseMove (render thread, inside the capture), so Z.rel is exactly the wheel movement of this event.
        const int wheel = NOWA::InputDeviceCore::getSingletonPtr()->getMouse()->getMouseState().Z.rel;
        if (wheel > 0)
        {
            this->rotateFactor += 10.0f;
        }
        else if (wheel < 0)
        {
            this->rotateFactor -= 10.0f;
        }

        // Normalise
        this->rotateFactor = std::fmod(this->rotateFactor, 360.0f);
        if (this->rotateFactor < 0.0f)
        {
            this->rotateFactor += 360.0f;
        }

        // Only the wheel input is accumulated here. movePlaceNode is the single owner of the placeNode orientation in all place modes
        // (yaw for normal/stack, surface alignment + yaw for stack orientated). Before, normal/stack mode set the orientation here only while
        // rotateFactor != 0: going back to exactly 0 degree kept the last angle, and the preview mesh was only updated on a mouse move.
    }

    void EditorManager::applyPlaceMovableTransform(void)
    {
        if (nullptr == this->tempPlaceMovableNode)
        {
            return;
        }

        NOWA::GraphicsModule::getInstance()->setNodeTransform(this->tempPlaceMovableNode,
            this->placeNode->_getDerivedPositionUpdated() + (this->placeNode->getOrientation() * MathHelper::getInstance()->getBottomCenterOfMesh(this->tempPlaceMovableNode, this->tempPlaceMovableObject)),
            this->placeNode->_getDerivedOrientationUpdated());
    }

    void EditorManager::applyGroupTransform(void)
    {
        // If there is a group of game objects, move them with their internal offset
        // This was hard: x-objects are loaded which had an position in the scene, these object shall be placed to the place node position but keeping the relative position
        // to each other. They should be placed so that the place node position is in the middle of all objects but y is zero, so that they can be placed at zero, no matter how
        // high the objects are placed ot each other

        for (size_t i = 0; i < this->groupGameObjectIds.size(); i++)
        {
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(std::get<0>(this->groupGameObjectIds[i]));

            // Place node position is global and on the top goes offset position (current object pos relative to center)
            Ogre::Vector3 targetPosition = this->placeNode->_getDerivedPositionUpdated() + (this->placeNode->_getDerivedOrientationUpdated() * std::get<1>(this->groupGameObjectIds[i]));

            auto physicsComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PhysicsComponent>());
            if (nullptr != physicsComponent && physicsComponent->getBody() != nullptr)
            {
                physicsComponent->setPosition(targetPosition);
                // Set orientation as the place node + the current object orientation
                physicsComponent->setOrientation(this->placeNode->_getDerivedOrientationUpdated() * std::get<2>(this->groupGameObjectIds[i]));
            }
            else
            {
                // If there is no physics component set the data directly for the game object scene node
                gameObjectPtr->setAttributePosition(targetPosition);
                // Set orientation as the place node + the current object orientation
                gameObjectPtr->setAttributeOrientation(this->placeNode->_getDerivedOrientationUpdated() * std::get<2>(this->groupGameObjectIds[i]) /** gameObjectPtr->getSceneNode()->getOrientation()*/);

                // NOWA::GraphicsModule::getInstance()->setNodeTransform(gameObjectPtr->getSceneNode(), targetPosition, this->placeNode->_getDerivedOrientationUpdated() * std::get<2>(this->groupGameObjectIds[i]) /**
                // gameObjectPtr->getSceneNode()->getOrientation()*/);
            }
        }
    }

    void EditorManager::destroyTempPlaceMovableObjectNode()
    {
        if (nullptr == this->tempPlaceMovableNode)
        {
            return;
        }

        this->tempPlaceMovableNode->detachAllObjects();

        // Remove from tracking on main thread BEFORE any render-thread destroy.
        NOWA::GraphicsModule::getInstance()->removeTrackedNode(this->tempPlaceMovableNode);

        auto nodeLocal = this->tempPlaceMovableNode;
        auto objectLocal = this->tempPlaceMovableObject;
        auto sceneManagerLocal = this->sceneManager;

        // Null out BEFORE the wait so nothing can re-add these during the wait window.
        this->tempPlaceMovableNode = nullptr;
        this->tempPlaceMovableObject = nullptr;

        // enqueueAndWait: main thread blocks here until render thread has finished
        // executing the lambda. Node and object are guaranteed fully destroyed
        // when this returns. No ring-buffer delay, no stale-pointer window.
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(
            [sceneManagerLocal, nodeLocal, objectLocal]()
            {
                if (nullptr != objectLocal)
                {
                    sceneManagerLocal->destroyMovableObject(objectLocal);
                }
                sceneManagerLocal->destroySceneNode(nodeLocal);
            },
            "EditorManager::destroyTempPlaceMovableObjectNode");
    }

    // More modern version: Everything placed is now item be default instead of entity! Even animation does work for item!
    // Unfortunately causes crash e.g. with spaceGun2.mesh
    void EditorManager::attachMeshToPlaceNode(const Ogre::String& meshName, NOWA::eType type, unsigned int descriptorId, Ogre::v1::Mesh* mesh)
    {
        // Note: Its always an entity, no matter if internally its an billboard or something else, because the entity is visible geometry for the editor!
        this->destroyTempPlaceMovableObjectNode();

        Ogre::v1::MeshPtr v1Mesh;
        Ogre::MeshPtr v2Mesh;

        // Helper: create as Item from a v1 mesh (imports if needed)
        auto createItemFromV1Mesh = [&](const Ogre::String& name, const Ogre::v1::MeshPtr& srcV1Mesh) -> Ogre::Item*
        {
            Ogre::MeshPtr importedV2Mesh;

            // Create or get the imported v2 mesh
            if ((importedV2Mesh = Ogre::MeshManager::getSingletonPtr()->getByName(name, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME)) == nullptr)
            {
                importedV2Mesh = Ogre::MeshManager::getSingletonPtr()->createByImportingV1(name, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, srcV1Mesh.get(),
                    true, // halfPos
                    true, // halfTexCoords
                    true  // qTangents
                );
            }

            if (nullptr == importedV2Mesh)
            {
                return nullptr;
            }

            Ogre::Item* item = this->sceneManager->createItem(importedV2Mesh);
            item->setName("PlaceEntity");
            item->setQueryFlags(AppStateManager::getSingletonPtr()->getGameObjectController()->getCategoryId("Default"));
            item->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);

            return item;
        };

        try
        {
            if (NOWA::PLANE == type || NOWA::MIRROR == type)
            {
                // These are special-cased below (mesh pointer passed in)
                throw Ogre::Exception(Ogre::Exception::ERR_RT_ASSERTION_FAILED, "", "");
            }

            // 1) Try V2 first (fast path)
            if ((v2Mesh = Ogre::MeshManager::getSingletonPtr()->getByName(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME)) == nullptr)
            {
                v2Mesh = Ogre::MeshManager::getSingletonPtr()->load(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
            }

            if (nullptr != v2Mesh)
            {
                this->tempPlaceMovableObject = this->sceneManager->createItem(v2Mesh);
                this->tempPlaceMovableObject->setName("PlaceEntity");
                this->tempPlaceMovableObject->setQueryFlags(AppStateManager::getSingletonPtr()->getGameObjectController()->getCategoryId("Default"));
                this->tempPlaceMovableObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
                ;
            }
            else
            {
                // If getByName/load returned null, force fallback to v1 path
                throw Ogre::Exception(Ogre::Exception::ERR_ITEM_NOT_FOUND, "", "");
            }
        }
        catch (Ogre::Exception&)
        {
            // 2) V2 failed (e.g. serializer "MeshSerializer_v2.1 R2" not found) -> fallback to V1
            try
            {
                if (NOWA::PLANE == type || NOWA::MIRROR == type)
                {
                    // Plane/Mirror come in as v1 mesh pointer
                    if (nullptr == mesh)
                    {
                        return;
                    }

                    Ogre::Item* item = nullptr;

                    // Import that v1 mesh into v2 and create Item
                    v1Mesh = Ogre::v1::MeshPtr(mesh);
                    item = createItemFromV1Mesh(meshName, v1Mesh);

                    // IMPORTANT: do not unload 'mesh' until after import
                    mesh->unload();

                    if (nullptr == item)
                    {
                        return;
                    }

                    this->tempPlaceMovableObject = item;
                }
                else
                {
                    // Load v1 mesh
                    if ((v1Mesh = Ogre::v1::MeshManager::getSingletonPtr()->getByName(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME)) == nullptr)
                    {
                        v1Mesh = Ogre::v1::MeshManager::getSingletonPtr()->load(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, Ogre::v1::HardwareBuffer::HBU_STATIC_WRITE_ONLY, Ogre::v1::HardwareBuffer::HBU_STATIC_WRITE_ONLY,
                            true, true);
                    }

                    if (nullptr == v1Mesh)
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[EditorManager] Error cannot create entity/item, because the mesh: '" + meshName + "' could not be created.");
                        return;
                    }

                    // Prefer Item even from V1 (import)
                    Ogre::Item* item = createItemFromV1Mesh(meshName, v1Mesh);

                    if (nullptr != item)
                    {
                        this->tempPlaceMovableObject = item;
                    }
                    else
                    {
                        // Last resort: show it as v1 Entity
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[EditorManager] Could create item for mesh: " + meshName);
                        // throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[EditorManager] Could create item for mesh: " + meshName + "\n", "NOWA");
                    }
                }
            }
            catch (...)
            {
                return;
            }
        }

        Ogre::Item* tempItem = dynamic_cast<Ogre::Item*>(this->tempPlaceMovableObject);
        if (nullptr != tempItem)
        {
            if (NOWA::PLANE == type)
            {
                tempItem->setDatablock("GroundDirtPlane");
            }

            // Change the addressing mode of the roughness map to wrap via code.
            Ogre::HlmsPbsDatablock* datablock = static_cast<Ogre::HlmsPbsDatablock*>(tempItem->getSubItem(0)->getDatablock());
            auto sampleBlock = datablock->getSamplerblock(Ogre::PBSM_ROUGHNESS);
            if (nullptr != sampleBlock)
            {
                Ogre::HlmsSamplerblock samplerblockCopy(*sampleBlock);
                samplerblockCopy.mU = Ogre::TAM_WRAP;
                samplerblockCopy.mV = Ogre::TAM_WRAP;
                samplerblockCopy.mW = Ogre::TAM_WRAP;
                datablock->setSamplerblock(Ogre::PBSM_ROUGHNESS, samplerblockCopy);
            }

            for (size_t i = 0; i < tempItem->getNumSubItems(); i++)
            {
                auto sourceDataBlock = dynamic_cast<Ogre::HlmsPbsDatablock*>(tempItem->getSubItem(i)->getDatablock());
                if (nullptr != sourceDataBlock)
                {
                    if (sourceDataBlock->getWorkflow() != Ogre::HlmsPbsDatablock::SpecularAsFresnelWorkflow && sourceDataBlock->getWorkflow() != Ogre::HlmsPbsDatablock::MetallicWorkflow)
                    {
                        sourceDataBlock->setFresnel(Ogre::Vector3(0.01f, 0.01f, 0.01f), false);
                        tempItem->getSubItem(i)->setDatablock(tempItem->getSubItem(i)->getDatablock());
                    }
                }
            }
        }

        this->createMeshPlaceNode(type, descriptorId);
    }

    void EditorManager::createMeshPlaceNode(NOWA::eType type, unsigned int descriptorId)
    {
        this->tempPlaceMovableNode = this->sceneManager->getRootSceneNode()->createChildSceneNode(Ogre::SCENE_DYNAMIC, Ogre::Vector3(0.0f, 20.0f, 0.0f));
        this->tempPlaceMovableNode->setName("TempPlaceEntityNode");
        this->tempPlaceMovableNode->attachObject(this->tempPlaceMovableObject);
        this->placeNode->setVisible(true);
        this->placeNode->setPosition(Ogre::Vector3(0.0f, 20.0f, 0.0f));
        this->placeNode->setOrientation(Ogre::Quaternion::IDENTITY);
        // A newly chosen mesh always starts unrotated. Before, the wheel angle of the previous mesh was taken over unnoticed.
        this->rotateFactor = 0.0f;
        this->selectionManager->clearSelection();
        this->applyPlaceMovableTransform();

        this->currentPlaceType = type;
        this->currentDescriptorId = descriptorId;
        this->manipulationMode = EDITOR_PLACE_MODE;

        boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(this->manipulationMode));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);
    }

    void EditorManager::attachOtherResourceToPlaceNode(NOWA::eType type, unsigned int descriptorId)
    {
        this->manipulationMode = EDITOR_PLACE_MODE;
        this->currentPlaceType = type;
        this->currentDescriptorId = descriptorId;

        // PLANE and MIRROR need procedural v1 mesh creation — editor logic, stays here.
        if (NOWA::PLANE == type)
        {
            Ogre::ResourcePtr resourceV1 = Ogre::v1::MeshManager::getSingletonPtr()->getResourceByName("Plane");
            if (nullptr != resourceV1)
            {
                Ogre::v1::MeshManager::getSingletonPtr()->destroyResourcePool("Plane");
                Ogre::v1::MeshManager::getSingletonPtr()->remove(resourceV1->getHandle());
            }
            Ogre::ResourcePtr resourceV2 = Ogre::MeshManager::getSingletonPtr()->getResourceByName("Plane");
            if (nullptr != resourceV2)
            {
                Ogre::MeshManager::getSingletonPtr()->destroyResourcePool("Plane");
                Ogre::MeshManager::getSingletonPtr()->remove(resourceV2->getHandle());
            }
            Ogre::v1::MeshPtr meshV1 = Ogre::v1::MeshManager::getSingleton().createPlane("Plane", "General", Ogre::Plane(Ogre::Vector3::UNIT_Y, 0.0f), 50.0f, 50.0f, 2, 2, true, 1, 20.0f, 20.0f, Ogre::Vector3::UNIT_Z,
                Ogre::v1::HardwareBuffer::HBU_STATIC, Ogre::v1::HardwareBuffer::HBU_STATIC);
            this->attachMeshToPlaceNode(meshV1->getName(), type, descriptorId, meshV1.get());
        }
        else if (NOWA::MIRROR == type)
        {
            Ogre::ResourcePtr resourceV1 = Ogre::v1::MeshManager::getSingletonPtr()->getResourceByName("Mirror");
            if (nullptr != resourceV1)
            {
                Ogre::v1::MeshManager::getSingletonPtr()->destroyResourcePool("Mirror");
                Ogre::v1::MeshManager::getSingletonPtr()->remove(resourceV1->getHandle());
            }
            Ogre::ResourcePtr resourceV2 = Ogre::MeshManager::getSingletonPtr()->getResourceByName("Mirror");
            if (nullptr != resourceV2)
            {
                Ogre::MeshManager::getSingletonPtr()->destroyResourcePool("Mirror");
                Ogre::MeshManager::getSingletonPtr()->remove(resourceV2->getHandle());
            }
            Ogre::v1::MeshPtr meshV1 = Ogre::v1::MeshManager::getSingleton().createPlane("Mirror", "General", Ogre::Plane(Ogre::Vector3::UNIT_Z, Ogre::Vector3::ZERO), 1.0f, 1.0f, 1, 1, true, 1, 1.0f, 1.0f, Ogre::Vector3::UNIT_Y,
                Ogre::v1::HardwareBuffer::HBU_STATIC, Ogre::v1::HardwareBuffer::HBU_STATIC);
            this->attachMeshToPlaceNode(meshV1->getName(), type, descriptorId, meshV1.get());
            Ogre::Item* tempItem = dynamic_cast<Ogre::Item*>(this->tempPlaceMovableObject);
            if (nullptr != tempItem)
            {
                tempItem->setDatablock("NOWAGlassRoughness2");
            }
        }
        else
        {
            // Everything else is fully descriptor-driven.
            const auto* desc = GameObjectFactory::getInstance()->findTypeDescriptor(descriptorId);
            if (nullptr != desc)
            {
                this->attachMeshToPlaceNode(desc->meshToDisplay, type, descriptorId);
            }
        }

        boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(this->manipulationMode));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);
    }

    void EditorManager::attachGroupToPlaceNode(const std::vector<unsigned long>& gameObjectIds)
    {
        if (gameObjectIds.size() > 0)
        {
            this->destroyTempPlaceMovableObjectNode();
            this->manipulationMode = EDITOR_PLACE_MODE;
            this->placeNode->setVisible(true);
            this->selectionManager->clearSelection();
            // A newly chosen group always starts unrotated
            this->rotateFactor = 0.0f;

            // Center calculation for applyGroupTransform etc. must only be calculated once! When attached!

            // First calculate the center and the deepest objects y-position and set that y position for center as offset for all objects

            Ogre::Vector3 center = Ogre::Vector3::ZERO;
            Ogre::Vector3 cumulated = Ogre::Vector3::ZERO;
            Ogre::Real lowestObjectY = std::numeric_limits<Ogre::Real>::max();

            this->groupGameObjectIds.resize(gameObjectIds.size());
            for (size_t i = 0; i < this->groupGameObjectIds.size(); i++)
            {
                std::get<0>(this->groupGameObjectIds[i]) = gameObjectIds[i];

                GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(std::get<0>(this->groupGameObjectIds[i]));
                const auto gameObjectComponents = gameObjectPtr->getComponents();

                // If its a gameobject with procedural component, then its mesh must be constructed first and then the movable object can be used.
                for (size_t i = 0; i < gameObjectComponents->size(); i++)
                {
                    auto component = std::get<COMPONENT>(gameObjectComponents->at(i)).get();
                    if (true == component->isProcedural())
                    {
                        component->postInit();
                    }
                }
                Ogre::Vector3 position = gameObjectPtr->getPosition();

                if (position.y < lowestObjectY)
                {
                    lowestObjectY = gameObjectPtr->getMovableObject()->getWorldAabbUpdated().getMinimum().y;
                }
                cumulated += position;
            }
            center = cumulated / static_cast<Ogre::Real>(this->groupGameObjectIds.size());
            center.y = lowestObjectY;

            // Next get rid of each absolute position in the scene, but get the relative position from each object to the center
            for (size_t i = 0; i < this->groupGameObjectIds.size(); i++)
            {
                GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(std::get<0>(this->groupGameObjectIds[i]));

                std::get<1>(this->groupGameObjectIds[i]) = gameObjectPtr->getPosition() - center;
                std::get<2>(this->groupGameObjectIds[i]) = gameObjectPtr->getOrientation();
            }

            // Usage this->groupGameObjectIds[i].second as new target position in applyGroupTarget! So that even stacking etc. does work, because the positions are not influenced by
            // this center offset calculation anymore!

            boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(this->manipulationMode));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);
        }
    }

    bool EditorManager::getRayStartPoint(const Ogre::Ray& hitRay)
    {
        // TODO: queue?
        bool success = this->getRayHitPoint(hitRay);
        // if the gizmo was hit
        if (true == success)
        {
            // actualize the startpoint
            this->oldHitPoint = this->hitPoint;
            this->isGizmoMoving = true;
        }
        return success;
    }

    std::tuple<bool, Ogre::Real, Ogre::Vector3> EditorManager::getTranslateYData(GameObject* gameObject)
    {
        std::tuple<bool, Ogre::Real, Ogre::Vector3> result = {false, 0.0f, Ogre::Vector3::ZERO};

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, gameObject, &result]()
        {
            bool success = false;
            Ogre::Vector3 internalHitPoint = Ogre::Vector3::ZERO;
            Ogre::Vector3 normal = Ogre::Vector3::ZERO;

            if (this->translateMode == EDITOR_TRANSLATE_MODE_STACK || this->translateMode == EDITOR_TRANSLATE_MODE_STACK_ORIENTATED)
            {
                Ogre::Item* hitMovableObject = nullptr;
                Ogre::Real closestDistance = 0.0f;

                Ogre::Ray hitRay(gameObject->getSceneNode()->getPosition() + Ogre::Vector3(0.0f, gameObject->getSize().y * 10.0f, 0.0f), Ogre::Vector3::NEGATIVE_UNIT_Y);
                this->placeObjectQuery->setRay(hitRay);

                std::vector<Ogre::MovableObject*> excludeMovableObjects(5);
                excludeMovableObjects[0] = gameObject->getMovableObject<Ogre::Item>();
                excludeMovableObjects[1] = this->gizmo->getArrowItemX();
                excludeMovableObjects[2] = this->gizmo->getArrowItemY();
                excludeMovableObjects[3] = this->gizmo->getArrowItemZ();
                excludeMovableObjects[4] = this->gizmo->getSphereItem();

                MathHelper::getInstance()->getRaycastFromPoint(this->placeObjectQuery, this->camera, internalHitPoint, (size_t&)hitMovableObject, closestDistance, normal, &excludeMovableObjects);

                if (nullptr == hitMovableObject)
                {
                    internalHitPoint = this->getHitPointOnFloor(hitRay);
                }

                if (auto* item = gameObject->getMovableObject<Ogre::Item>())
                {
                    internalHitPoint += MathHelper::getInstance()->getBottomCenterOfMesh(gameObject->getSceneNode(), item);
                }

                success = true;
            }

            if (EDITOR_TRANSLATE_MODE_STACK_ORIENTATED != this->translateMode)
            {
                normal = Ogre::Vector3::ZERO;
            }

            result = std::make_tuple(success, internalHitPoint.y, normal); // Set the result
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "EditorManager::getTranslateYData");

        return result;
    }

    Ogre::Vector3 EditorManager::calculateGizmoGridTranslation(const Ogre::Vector3& gridFactor, const Ogre::Vector3& internalHitPoint, Ogre::MovableObject* movableObject)
    {
        Ogre::Vector3 newPos = internalHitPoint;
        // Attention: a copied procedural object has no item yet (component builds it later) and a flat object has a size of 0 on one axis.
        // The grid factor then was 0 or +-infinity (empty bounding box) and the division made the position NaN: the game object vanished.
        if (nullptr == movableObject || nullptr == movableObject->getParentNode())
        {
            return newPos;
        }
        Ogre::Vector3 localPoint = movableObject->getParentNode()->_getDerivedOrientationUpdated().Inverse() * (newPos - movableObject->getParentNode()->_getDerivedPositionUpdated());

        auto snapAxis = [](Ogre::Real value, Ogre::Real factor) -> Ogre::Real
        {
            if (false == std::isfinite(factor) || Ogre::Math::Abs(factor) < 0.0001f)
            {
                return value;
            }
            return round(value / factor) * factor;
        };

        // Round the local point to the nearest grid size, considering different sizes for x and z axes
        localPoint.x = snapAxis(localPoint.x, gridFactor.x);
        localPoint.y = snapAxis(localPoint.y, gridFactor.y);
        localPoint.z = snapAxis(localPoint.z, gridFactor.z);
        newPos = movableObject->getParentNode()->_getDerivedOrientationUpdated() * localPoint + movableObject->getParentNode()->_getDerivedPositionUpdated();

        return newPos;
    }

    Ogre::Vector3 EditorManager::rotateAroundPoint(const Ogre::Vector3& point, const Ogre::Vector3& center, const Ogre::Quaternion& rotation)
    {
        Ogre::Vector3 offset = point - center;
        offset = rotation * offset;
        return center + offset;
    }

    void EditorManager::moveObjects(Ogre::Vector3& offset)
    {
        if (this->gridStep > 0.0f)
        {
            Ogre::Vector3 oldGridPos;
            Ogre::Vector3 newGridPos;
            // Special case, the grid has the size of the objects bounding box
            if (1 == this->getSelectionManager()->getSelectedGameObjects().size() && GetAsyncKeyState(VK_LMENU))
            {
                auto gameObject = this->getSelectionManager()->getSelectedGameObjects().begin()->second.gameObject;

                oldGridPos = MathHelper::getInstance()->calculateGridValue(this->gridStep, this->gizmo->getPosition());

                this->gizmo->translate(offset);
                newGridPos = MathHelper::getInstance()->calculateGridValue(this->gridStep, this->gizmo->getPosition());
            }
            else
            {
                // first calculate the old grid position
                oldGridPos = MathHelper::getInstance()->calculateGridValue(1.0f, this->gizmo->getPosition());

                // translate the select node to the new position
                this->gizmo->translate(offset);

                // then calculate the new grid position after the select node has been translated
                newGridPos = MathHelper::getInstance()->calculateGridValue(1.0f, this->gizmo->getPosition());
            }
            // translate the objects to the new mouse position
            offset = newGridPos - oldGridPos;
        }
        else
        {
            // translate the select node to the new position directly
            this->gizmo->translate(offset);
        }

        auto selectedGameObjects = this->selectionManager->getSelectedGameObjects();

        size_t i = 0;
        // Set the new position for either physics component or the game object
        for (const auto& selectedGameObject : selectedGameObjects)
        {
            // Get y-data (stack translate mode?)
            auto hitData = this->getTranslateYData(selectedGameObject.second.gameObject);

            bool success = std::get<0>(hitData);
            Ogre::Real height = std::get<1>(hitData);
            Ogre::Vector3 normal = std::get<2>(hitData);

            if (true == success)
            {
                offset = Ogre::Vector3(offset.x, 0.0f, offset.z);
            }
            auto physicsComponent = makeStrongPtr(selectedGameObject.second.gameObject->getComponent<PhysicsComponent>());

            if (nullptr != physicsComponent && physicsComponent->getBody() != nullptr)
            {
                // Attention: The new position must be based on the body position, not on the scene node position. The body sets its node via the interpolation
                // buffer (updateNodePosition), so the node is still on its way (one or more frames behind). Adding the offset to the node position lost a part of
                // every mouse move: the game object crawled behind the gizmo and several selected game objects drifted apart.
                Ogre::Vector3 bodyPosition = physicsComponent->getBody()->getPosition();
                if (true == success)
                {
                    bodyPosition.y = height;
                }

                if (GetAsyncKeyState(VK_LMENU))
                {
                    Ogre::Vector3 internalHitPoint = this->gizmo->getPosition() + this->selectedObjectsStartOffsets[i];
                    Ogre::Vector3 newGridPoint = this->calculateGizmoGridTranslation(this->boundingBoxSize * this->gridStep, internalHitPoint, selectedGameObject.second.gameObject->getMovableObject());

                    if (this->constraintAxis.x != 0.0f)
                    {
                        newGridPoint = Ogre::Vector3(this->constraintAxis.x, newGridPoint.y, newGridPoint.z);
                    }
                    if (this->constraintAxis.y != 0.0f)
                    {
                        newGridPoint = Ogre::Vector3(newGridPoint.x, this->constraintAxis.y, newGridPoint.z);
                    }
                    if (this->constraintAxis.z != 0.0f)
                    {
                        newGridPoint = Ogre::Vector3(newGridPoint.x, newGridPoint.y, this->constraintAxis.z);
                    }

                    physicsComponent->setPosition(newGridPoint);
                }
                else
                {
                    const Ogre::Vector3 newPosition = bodyPosition + offset;
                    physicsComponent->setKinematicPositionOrientation(newPosition, physicsComponent->getBody()->getOrientation());
                    // The node follows at once: all interpolation buffers get the new position (else they blend from the old one) and the node is set directly
                    // (runs on the render thread, as all editor input).
                    NOWA::GraphicsModule::getInstance()->teleportNodePosition(selectedGameObject.second.gameObject->getSceneNode(), newPosition, true);
                    NOWA::GraphicsModule::getInstance()->setNodePosition(selectedGameObject.second.gameObject->getSceneNode(), newPosition, true);
                }
                if (Ogre::Vector3::ZERO != normal)
                {
                    physicsComponent->setDirection(normal, Ogre::Vector3::NEGATIVE_UNIT_Y);
                }
            }
            else
            {
                if (true == success)
                {
                    /*ENQUEUE_RENDER_COMMAND_MULTI_WAIT("EditorManager::moveObjects1", _2(selectedGameObject, height),
                        { selectedGameObject.second.gameObject->getSceneNode()->setPosition(selectedGameObject.second.gameObject->getSceneNode()->getPosition().x, height, selectedGameObject.second.gameObject->getSceneNode()->getPosition().z); });*/

                    // Ogre::Vector3 translatePosition = selectedGameObject.second.gameObject->getSceneNode()->getPosition() + offset;
                    NOWA::GraphicsModule::getInstance()->setNodePosition(selectedGameObject.second.gameObject->getSceneNode(),
                        Ogre::Vector3(selectedGameObject.second.gameObject->getSceneNode()->getPosition().x, height, selectedGameObject.second.gameObject->getSceneNode()->getPosition().z), false);
                }

                if (GetAsyncKeyState(VK_LMENU))
                {
                    Ogre::Vector3 internalHitPoint = this->gizmo->getPosition() /* + this->selectedObjectsStartOffsets[i]*/;
                    // Ogre::Vector3 internalHitPoint = selectedGameObject.second.gameObject->getPosition() - this->gizmo->getPosition();

                    Ogre::Vector3 newGridPoint = this->calculateGizmoGridTranslation(this->boundingBoxSize * this->gridStep, internalHitPoint, selectedGameObject.second.gameObject->getMovableObject());
                    if (this->constraintAxis.x != 0.0f)
                    {
                        newGridPoint = Ogre::Vector3(this->constraintAxis.x, newGridPoint.y, newGridPoint.z);
                    }
                    if (this->constraintAxis.y != 0.0f)
                    {
                        newGridPoint = Ogre::Vector3(newGridPoint.x, this->constraintAxis.y, newGridPoint.z);
                    }
                    if (this->constraintAxis.z != 0.0f)
                    {
                        newGridPoint = Ogre::Vector3(newGridPoint.x, newGridPoint.y, this->constraintAxis.z);
                    }

                    /*ENQUEUE_RENDER_COMMAND_MULTI_WAIT("", _2(selectedGameObject, newGridPoint), {
                        selectedGameObject.second.gameObject->getSceneNode()->setPosition(newGridPoint);
                    });*/

                    NOWA::GraphicsModule::getInstance()->setNodePosition(selectedGameObject.second.gameObject->getSceneNode(), newGridPoint);
                }
                else
                {
                    /*ENQUEUE_RENDER_COMMAND_MULTI_WAIT("", _2(selectedGameObject, offset), {
                        selectedGameObject.second.gameObject->getSceneNode()->translate(offset);
                    });*/

                    Ogre::Vector3 translatePosition = selectedGameObject.second.gameObject->getSceneNode()->getPosition() + offset;
                    NOWA::GraphicsModule::getInstance()->setNodePosition(selectedGameObject.second.gameObject->getSceneNode(), translatePosition);
                }

                if (Ogre::Vector3::ZERO != normal)
                {
                    // TODO: How to use interpolation?
                    NOWA::GraphicsModule::RenderCommand renderCommand = [this, selectedGameObject, normal]()
                    {
                        selectedGameObject.second.gameObject->getSceneNode()->setDirection(normal, Ogre::Node::TS_PARENT, Ogre::Vector3::NEGATIVE_UNIT_Y);
                    };
                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "EditorManager::moveObjects2");
                }
            }

            i++;
        }

        // Draw line and set caption with current translation offset
        Ogre::Vector3 translatedDistanceVector;
        if (this->gridStep > 0.0f)
        {
            translatedDistanceVector = MathHelper::getInstance()->calculateGridValue(this->gridStep, this->gizmo->getPosition() - this->translateStartPoint);
        }
        else
        {
            translatedDistanceVector = this->gizmo->getPosition() - this->translateStartPoint;
        }

        switch (this->gizmo->getState())
        {
        case Gizmo::GIZMO_ARROW_X:
        {
            this->gizmo->drawLine(this->translateStartPoint, this->gizmo->getPosition(), 1.0f, "RedNoLighting");
            this->gizmo->setTranslationCaption(Ogre::StringConverter::toString(translatedDistanceVector.x), Ogre::ColourValue::Black);
            break;
        }
        case Gizmo::GIZMO_ARROW_Y:
        {
            this->gizmo->drawLine(this->translateStartPoint, this->gizmo->getPosition(), 1.0f, "GreenNoLighting");
            this->gizmo->setTranslationCaption(Ogre::StringConverter::toString(translatedDistanceVector.y), Ogre::ColourValue::Black);
            break;
        }
        case Gizmo::GIZMO_ARROW_Z:
        {
            this->gizmo->drawLine(this->translateStartPoint, this->gizmo->getPosition(), 1.0f, "BlueNoLighting");
            this->gizmo->setTranslationCaption(Ogre::StringConverter::toString(translatedDistanceVector.z), Ogre::ColourValue::Black);
            break;
        }
        case Gizmo::GIZMO_SPHERE:
        {
            this->gizmo->drawLine(this->translateStartPoint, this->gizmo->getPosition(), 1.0f, "YellowNoLighting");
            this->gizmo->setTranslationCaption(Ogre::StringConverter::toString(translatedDistanceVector), Ogre::ColourValue(1.0f, 0.0f, 1.0f, 1.0f));
            break;
        }
        }
    }

    void EditorManager::rotateObjects(void)
    {
        /*MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::EditBox>("DebugLabel")->setCaption("-f: " + Ogre::StringConverter::toString(Ogre::Math::RadiansToDegrees(fromAngle))
        + " t: " + Ogre::StringConverter::toString(Ogre::Math::RadiansToDegrees(toAngle)));*/

        // MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Window>("manipulationWindow")->setCaption("");

        this->oldGizmoOrientation = this->gizmo->getOrientation();

        bool yRotation = false;
        Ogre::Vector3 gizmoDirectionX = this->gizmo->getSelectedNode()->_getDerivedOrientationUpdated().xAxis();
        Ogre::Vector3 gizmoDirectionY = this->gizmo->getSelectedNode()->_getDerivedOrientationUpdated().yAxis();
        Ogre::Vector3 gizmoDirectionZ = this->gizmo->getSelectedNode()->_getDerivedOrientationUpdated().zAxis();

        Ogre::Vector3 destDir = this->hitPoint - this->gizmo->getPosition();
        Ogre::Vector3 srcDir = this->oldHitPoint - this->gizmo->getPosition();

        // Mouse right on the pivot: the direction is undefined and jumps around, so do not rotate for this step
        if (destDir.squaredLength() < 1e-8f || srcDir.squaredLength() < 1e-8f)
        {
            return;
        }

        destDir.normalise();
        srcDir.normalise();

        Ogre::Vector3 firstHitDirection = this->startHitPoint - this->gizmo->getPosition();
        firstHitDirection.normalise();

        Ogre::Quaternion rotation = Ogre::Quaternion::IDENTITY;

        // Separate from 'rotation' above: this uses the ACTUAL CURRENT world-space
        // axis (gizmoDirectionX/Y/Z), not the fixed local UNIT_Y/Z/X constant.
        // 'rotation' is only valid for post-multiply composition (gizmo->rotate(),
        // and MODE1's own-axis rotation). Anything that operates in world space --
        // rotating a position offset around an external pivot (MODE2) -- needs this
        // one instead, or it silently uses the wrong axis as soon as the reference
        // orientation is no longer world-aligned (e.g. after a prior MODE1 rotation).
        Ogre::Quaternion worldRotation = Ogre::Quaternion::IDENTITY;

        // Check whether the absolute rotation is negative or positive. Positive means counter clockwise
        bool counterClockWise = (this->absoluteAngle >= 0.0f);

        switch (this->gizmo->getState())
        {
        case Gizmo::GIZMO_ARROW_X:
        {
            if (EDITOR_TRANSLATE_MODE_STACK == this->placeMode || EDITOR_TRANSLATE_MODE_STACK_ORIENTATED == this->placeMode)
            {
                yRotation = true;
            }
            // Get the correct angle with direction sign from src hit direction to dest hit direction, which is just a relative delta, calculated between this function calls
            Ogre::Radian angleDelta = MathHelper::getInstance()->getSignedAngleAroundAxis(srcDir, destDir, gizmoDirectionY);
            // Calculate the absolute angle
            this->absoluteAngle -= angleDelta.valueRadians();

            Ogre::Real fromAngle = MathHelper::getInstance()->getSignedAngleAroundAxis(firstHitDirection, this->rotateStartOrientationGizmoX.xAxis(), gizmoDirectionY).valueRadians();
            // Get the end angle, which is from + absolute angle. Note that absolute angle is necessary to avoid skweing when going over 180 degree,
            // so its possible to rotate e.g. 1243 degree
            Ogre::Real toAngle = fromAngle + this->absoluteAngle;

            this->gizmo->drawCircle(this->rotateStartOrientationGizmoX, fromAngle, toAngle, counterClockWise, 1.0f, "TransparentRedNoLighting");

            // NOTE: this rotation quaternion's axis is a FIXED LOCAL body-frame axis
            // (Ogre::Vector3::UNIT_Y), NOT a world-space direction. this->gizmo->rotate()
            // uses TS_LOCAL internally (post-multiply: newOrientation = oldOrientation * rotation),
            // which is exactly what makes a fixed local axis correct regardless of the
            // gizmo's current tilt. DO NOT replace UNIT_Y/UNIT_Z/UNIT_X here with the
            // gizmoDirectionX/Y/Z world-space vectors -- that was tried and it broke the
            // gizmo (caused it to spin around arbitrary axes), because it would then be
            // transformed twice: once by this computation, once again by rotate()'s own
            // internal post-multiply.
            if (this->gridStep > 0.0f)
            {
                this->stepAngleDelta += Ogre::Math::Abs(angleDelta.valueDegrees());
                if (this->stepAngleDelta >= this->gridStep)
                {
                    if (angleDelta.valueDegrees() <= 0.0f)
                    {
                        rotation = Ogre::Quaternion(Ogre::Degree(-this->gridStep), Ogre::Vector3::UNIT_Y);
                        worldRotation = Ogre::Quaternion(Ogre::Degree(-this->gridStep), gizmoDirectionY);
                    }
                    else
                    {
                        rotation = Ogre::Quaternion(Ogre::Degree(this->gridStep), Ogre::Vector3::UNIT_Y);
                        worldRotation = Ogre::Quaternion(Ogre::Degree(this->gridStep), gizmoDirectionY);
                    }
                    // this->absoluteAngle = MathHelper::getInstance()->calculateRotationGridValue(this->gridStep, this->absoluteAngle);
                    this->absoluteAngle = MathHelper::getInstance()->calculateRotationGridValue(this->gizmo->getSelectedNode()->_getDerivedOrientationUpdated(), this->gridStep, this->absoluteAngle);
                    this->stepAngleDelta -= this->gridStep;
                }
            }
            else
            {
                rotation = Ogre::Quaternion(angleDelta, Ogre::Vector3::UNIT_Y);
                worldRotation = Ogre::Quaternion(angleDelta, gizmoDirectionY);
            }
            this->gizmo->setRotationCaption(Ogre::StringConverter::toString(Ogre::Math::RadiansToDegrees(this->absoluteAngle)), Ogre::ColourValue::Black);

            break;
        }
        case Gizmo::GIZMO_ARROW_Y:
        {
            Ogre::Radian angleDelta = MathHelper::getInstance()->getSignedAngleAroundAxis(srcDir, destDir, gizmoDirectionZ);
            this->absoluteAngle -= angleDelta.valueRadians();

            Ogre::Real fromAngle = MathHelper::getInstance()->getSignedAngleAroundAxis(firstHitDirection, this->rotateStartOrientationGizmoY.xAxis(), gizmoDirectionZ).valueRadians();
            Ogre::Real toAngle = fromAngle + this->absoluteAngle;

            this->gizmo->drawCircle(this->rotateStartOrientationGizmoY, fromAngle, toAngle, counterClockWise, 1.0f, "TransparentGreenNoLighting");
            if (this->gridStep > 0.0f)
            {
                this->stepAngleDelta += Ogre::Math::Abs(angleDelta.valueDegrees());
                if (this->stepAngleDelta >= this->gridStep)
                {
                    if (angleDelta.valueDegrees() <= 0.0f)
                    {
                        rotation = Ogre::Quaternion(Ogre::Degree(-this->gridStep), Ogre::Vector3::UNIT_Z);
                        worldRotation = Ogre::Quaternion(Ogre::Degree(-this->gridStep), gizmoDirectionZ);
                    }
                    else
                    {
                        rotation = Ogre::Quaternion(Ogre::Degree(this->gridStep), Ogre::Vector3::UNIT_Z);
                        worldRotation = Ogre::Quaternion(Ogre::Degree(this->gridStep), gizmoDirectionZ);
                    }
                    this->absoluteAngle = MathHelper::getInstance()->calculateRotationGridValue(this->gridStep, this->absoluteAngle);
                    this->stepAngleDelta -= this->gridStep;
                }
            }
            else
            {
                rotation = Ogre::Quaternion(angleDelta, Ogre::Vector3::UNIT_Z);
                worldRotation = Ogre::Quaternion(angleDelta, gizmoDirectionZ);
            }
            this->gizmo->setRotationCaption(Ogre::StringConverter::toString(Ogre::Math::RadiansToDegrees(this->absoluteAngle)), Ogre::ColourValue::Black);

            break;
        }
        case Gizmo::GIZMO_ARROW_Z:
        {
            // Z was really hard to get right, because it must be orientated 270 degree about z instead of 90, see gizmo.cpp!
            Ogre::Radian angleDelta = MathHelper::getInstance()->getSignedAngleAroundAxis(srcDir, destDir, gizmoDirectionX);
            this->absoluteAngle -= angleDelta.valueRadians();

            Ogre::Real fromAngle = MathHelper::getInstance()->getSignedAngleAroundAxis(firstHitDirection, this->rotateStartOrientationGizmoZ.xAxis(), gizmoDirectionX).valueRadians();
            Ogre::Real toAngle = fromAngle + this->absoluteAngle;

            this->gizmo->drawCircle(this->rotateStartOrientationGizmoZ, fromAngle, toAngle, counterClockWise, 1.0f, "TransparentBlueNoLighting");

            if (this->gridStep > 0.0f)
            {
                this->stepAngleDelta += Ogre::Math::Abs(angleDelta.valueDegrees());
                if (this->stepAngleDelta >= this->gridStep)
                {
                    if (angleDelta.valueDegrees() <= 0.0f)
                    {
                        rotation = Ogre::Quaternion(Ogre::Degree(-this->gridStep), Ogre::Vector3::UNIT_X);
                        worldRotation = Ogre::Quaternion(Ogre::Degree(-this->gridStep), gizmoDirectionX);
                    }
                    else
                    {
                        rotation = Ogre::Quaternion(Ogre::Degree(this->gridStep), Ogre::Vector3::UNIT_X);
                        worldRotation = Ogre::Quaternion(Ogre::Degree(this->gridStep), gizmoDirectionX);
                    }
                    this->absoluteAngle = MathHelper::getInstance()->calculateRotationGridValue(this->gridStep, this->absoluteAngle);
                    this->stepAngleDelta -= this->gridStep;
                }
            }
            else
            {
                rotation = Ogre::Quaternion(angleDelta, Ogre::Vector3::UNIT_X);
                worldRotation = Ogre::Quaternion(angleDelta, gizmoDirectionX);
            }
            this->gizmo->setRotationCaption(Ogre::StringConverter::toString(Ogre::Math::RadiansToDegrees(this->absoluteAngle)), Ogre::ColourValue::Black);

            break;
        }
        }

        this->gizmo->rotate(rotation);

        // Note: rotation is just current for one axis, but in order to rotate and translate objects correctly, rotation all axes are required, so use gizmoRotationDelta
        Ogre::Quaternion gizmoRotationDelta = this->gizmo->getOrientation() * this->oldGizmoOrientation.Inverse();

        auto selectedGameObjects = this->selectionManager->getSelectedGameObjects();

        // Check if rotation is about y, and ray cast objects below to manipulate the height
        if (true == yRotation)
        {
            // Set the new position for either physics component or the game object
            for (const auto& selectedGameObject : selectedGameObjects)
            {
                // Get y-data (stack translate mode?)
                auto hitData = this->getTranslateYData(selectedGameObject.second.gameObject);

                bool success = std::get<0>(hitData);
                Ogre::Real height = std::get<1>(hitData);
                Ogre::Vector3 normal = std::get<2>(hitData);

                auto physicsComponent = makeStrongPtr(selectedGameObject.second.gameObject->getComponent<PhysicsComponent>());
                if (nullptr != physicsComponent && nullptr != physicsComponent->getBody())
                {
                    if (EDITOR_ROTATE_MODE1 == this->manipulationMode)
                    {
                        // MODE1 = object rotates about its OWN current local axis, no pivot.
                        // This must use the SAME composition convention as this->gizmo->rotate()
                        // above (post-multiply, local axis) -- NOT pre-multiply -- otherwise it
                        // only happens to match on the very first rotation from an unrotated
                        // state and drifts onto the wrong axis after that.
                        Ogre::Quaternion orientation = physicsComponent->getOrientation();
                        Ogre::Quaternion localRotation = orientation * rotation; // FIX: was rotation * orientation
                        physicsComponent->setKinematicPositionOrientation(physicsComponent->getBody()->getPosition(), localRotation);
                    }
                    else if (EDITOR_ROTATE_MODE2 == this->manipulationMode)
                    {
                        // MODE2 = multiple objects rotate together around the gizmo's world
                        // pivot point -- this needs the actual world-space axis
                        // (worldRotation), not the fixed-local-axis 'rotation'. Using
                        // 'rotation' here worked only by coincidence while everything was
                        // still world-aligned; it breaks as soon as a prior MODE1 rotation
                        // tilts the reference orientation away from world axes.
                        rotatePhysicsAroundPivot(selectedGameObject.second.gameObject, physicsComponent.get(), this->gizmo->getPosition(), worldRotation);

                        if (Ogre::Vector3::ZERO != normal)
                        {
                            physicsComponent->setDirection(normal, Ogre::Vector3::NEGATIVE_UNIT_Y);
                        }
                    }
                }
                else
                {
                    if (EDITOR_ROTATE_MODE1 == this->manipulationMode)
                    {
                        Ogre::Quaternion orientation = selectedGameObject.second.gameObject->getOrientation();
                        Ogre::Quaternion localRotation = orientation * rotation; // FIX: was rotation * orientation

                        NOWA::GraphicsModule::getInstance()->setNodeOrientation(selectedGameObject.second.gameObject->getSceneNode(), localRotation);
                    }
                    else if (EDITOR_ROTATE_MODE2 == this->manipulationMode)
                    {
                        // Get the position and orientation of the entity
                        Ogre::Vector3 position = selectedGameObject.second.gameObject->getPosition();
                        Ogre::Quaternion orientation = selectedGameObject.second.gameObject->getOrientation();

                        // Calculate the new position relative to the gizmo's center
                        Ogre::Vector3 newPosition = rotateAroundPoint(position, this->gizmo->getPosition(), worldRotation);

                        // Set the new position and calculate the new orientation - BOTH routed
                        // through GraphicsModule's buffer, never mix with a direct setPosition()/
                        // setOrientation() call on the same node in the same operation, or the
                        // buffer will silently overwrite whichever one it doesn't know about on
                        // the very next render frame.
                        NOWA::GraphicsModule::getInstance()->setNodePosition(selectedGameObject.second.gameObject->getSceneNode(), newPosition);

                        // Rotate around the gizmo's position -- world-space pivot rotation, use
                        // the actual current world axis (worldRotation), not the fixed local axis.
                        Ogre::Quaternion localRotation = worldRotation * orientation;
                        NOWA::GraphicsModule::getInstance()->setNodeOrientation(selectedGameObject.second.gameObject->getSceneNode(), localRotation);

                        if (Ogre::Vector3::ZERO != normal)
                        {
                            NOWA::GraphicsModule::RenderCommand renderCommand = [this, selectedGameObject, normal]()
                            {
                                // TODO: PAC has already setDirection solved, so write setDirection in GO and use the algo and internally use the updateNoteOrientation!
                                selectedGameObject.second.gameObject->getSceneNode()->setDirection(normal, Ogre::Node::TS_PARENT, Ogre::Vector3::NEGATIVE_UNIT_Y);
                            };
                            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "EditorManager::rotateObjects");
                        }
                    }
                }
            }
        }
        else
        {
            unsigned int i = 0;
            // Set the new position for either physics component or the game object
            for (const auto& selectedGameObject : selectedGameObjects)
            {
                auto physicsComponent = makeStrongPtr(selectedGameObject.second.gameObject->getComponent<PhysicsComponent>());
                if (nullptr != physicsComponent && physicsComponent->getBody() != nullptr)
                {
                    if (EDITOR_ROTATE_MODE1 == this->manipulationMode)
                    {
                        Ogre::Quaternion orientation = physicsComponent->getOrientation();
                        Ogre::Quaternion localRotation = orientation * rotation; // FIX: was rotation * orientation
                        physicsComponent->setOrientation(localRotation);

                        physicsComponent->setKinematicPositionOrientation(physicsComponent->getBody()->getPosition(), localRotation);
                    }
                    else if (EDITOR_ROTATE_MODE2 == this->manipulationMode)
                    {
                        // Position AND orientation from the body, see rotatePhysicsAroundPivot
                        rotatePhysicsAroundPivot(selectedGameObject.second.gameObject, physicsComponent.get(), this->gizmo->getPosition(), worldRotation);
                    }
                }
                else
                {
                    if (EDITOR_ROTATE_MODE1 == this->manipulationMode)
                    {
                        Ogre::Quaternion orientation = selectedGameObject.second.gameObject->getOrientation();
                        Ogre::Quaternion localRotation = orientation * rotation; // FIX: was rotation * orientation
                        NOWA::GraphicsModule::getInstance()->setNodeOrientation(selectedGameObject.second.gameObject->getSceneNode(), localRotation);
                    }
                    else if (EDITOR_ROTATE_MODE2 == this->manipulationMode)
                    {
                        Ogre::Vector3 position = selectedGameObject.second.gameObject->getPosition();
                        Ogre::Quaternion orientation = selectedGameObject.second.gameObject->getOrientation();

                        // Rotate position around gizmo center using helper -- world-space pivot
                        // rotation, needs the actual current world axis (worldRotation).
                        Ogre::Vector3 newPosition = rotateAroundPoint(position, gizmo->getPosition(), worldRotation);

                        // Apply rotation delta to orientation -- same world-space axis
                        Ogre::Quaternion newOrientation = worldRotation * orientation;

                        NOWA::GraphicsModule::getInstance()->setNodeOrientation(selectedGameObject.second.gameObject->getSceneNode(), newOrientation);
                        NOWA::GraphicsModule::getInstance()->setNodePosition(selectedGameObject.second.gameObject->getSceneNode(), newPosition);
                    }
                }
                i++;
            }
        }
    }

    void EditorManager::scaleObjects(Ogre::Vector3& offset)
    {
        auto selectedGameObjects = this->selectionManager->getSelectedGameObjects();
        for (const auto& entry : selectedGameObjects)
        {
            if (this->gridStep > 0.0f)
            {
                // first calculate the old grid position
                Ogre::Vector3 oldGridPos = MathHelper::getInstance()->calculateGridValue(this->gridStep, this->gizmo->getPosition());

                // translate the select node to the new position
                this->gizmo->translate(offset);

                // then calculate the new grid position after the select node has been translated
                Ogre::Vector3 newGridPos = MathHelper::getInstance()->calculateGridValue(this->gridStep, this->gizmo->getPosition());
                // translate the objects to the new mouse position
                offset = newGridPos - oldGridPos;
            }

            Ogre::Vector3 scaleFactor = offset;
            {
                // vertices[i + subMeshOffset] = (orientation * (vec * scale)) + pos;

                auto physicsComponent = makeStrongPtr(entry.second.gameObject->getComponent<PhysicsComponent>());
                if (nullptr != physicsComponent && nullptr != physicsComponent->getBody())
                {
                    Ogre::Vector3 currentScale = entry.second.gameObject->getSceneNode()->getScale();
                    Ogre::Vector3 newScale = currentScale + scaleFactor;
                    // Prevent scaling below zero
                    newScale.makeCeil(Ogre::Vector3(0.1f, 0.1f, 0.1f));

                    physicsComponent->setScale(newScale);
                }
                else
                {
                    Ogre::Vector3 currentScale = entry.second.gameObject->getSceneNode()->getScale();
                    Ogre::Vector3 newScale = currentScale + scaleFactor;
                    // Prevent scaling below zero
                    newScale.makeCeil(Ogre::Vector3(0.1f, 0.1f, 0.1f));

                    /*ENQUEUE_RENDER_COMMAND_MULTI_WAIT("", _2(entry, newScale), {
                        entry.second.gameObject->getSceneNode()->setScale(newScale);
                    });*/

                    NOWA::GraphicsModule::getInstance()->setNodeScale(entry.second.gameObject->getSceneNode(), newScale);
                }
            }
        }
    }

    void EditorManager::setConstraintAxis(const Ogre::Vector3& constraintAxis)
    {
        this->constraintAxis = constraintAxis;
        if (nullptr != this->gizmo)
        {
            this->gizmo->setConstraintAxis(constraintAxis);
        }
    }

    Ogre::Vector3 EditorManager::calculateUnitScaleFactor(const Ogre::Vector3& translateVector)
    {
        // Calculate the mouse Y-axis movement
        Ogre::Real deltaY = this->hitPoint.y - this->oldHitPoint.y;

        // Determine the scaling factor based on mouse movement direction
        Ogre::Real scaleFactor = (deltaY > 0.0f ? 1.0f : -1.0f) * translateVector.length();

        return Ogre::Vector3(scaleFactor, scaleFactor, scaleFactor);
    }

    void EditorManager::update(Ogre::Real dt)
    {
        if (EDITOR_PLACE_MODE == this->manipulationMode)
        {
            // Rotation of the place node is done per mouse wheel event in handleMouseMove
        }
        else if (EDITOR_PICKER_MODE == this->manipulationMode && false == this->selectionManager->getIsSelectingRectangle())
        {
            this->pickForce += static_cast<Ogre::Real>(NOWA::InputDeviceCore::getSingletonPtr()->getMouse()->getMouseState().Z.rel) / 100.0f;
        }
        else if (true == this->mouseIdPressed && (EDITOR_TERRAIN_MODIFY_MODE == this->manipulationMode || EDITOR_TERRAIN_SMOOTH_MODE == this->manipulationMode || EDITOR_TERRAIN_PAINT_MODE == this->manipulationMode))
        {
            if (nullptr != this->terraComponent)
            {
                auto hitData = this->terraComponent->checkRayIntersect(this->mouseHitRay);
                if (true == std::get<0>(hitData))
                {
                    if (EDITOR_TERRAIN_MODIFY_MODE == this->manipulationMode)
                    {
                        this->terraComponent->modifyTerrain(std::get<1>(hitData), this->terraComponent->getStrength() * dt * 60.0f);
                    }
                    else if (EDITOR_TERRAIN_SMOOTH_MODE == this->manipulationMode)
                    {
                        this->terraComponent->smoothTerrain(std::get<1>(hitData), this->terraComponent->getStrength() * dt * 60.0f);
                    }
                    else if (EDITOR_TERRAIN_PAINT_MODE == this->manipulationMode)
                    {
                        this->terraComponent->paintTerrain(std::get<1>(hitData), this->terraComponent->getBrushIntensity() * dt * 60.0f, this->terraComponent->getImageLayerId());
                    }
                }
            }
        }

        this->gizmo->update();
        this->viewportGrid->update();

        if (this->timeSinceLastUpdate <= 0.0f)
        {
            if (true == this->selectionManager->getSelectedGameObjects().empty())
            {
                if (true == this->gizmo->isEnabled())
                {
                    this->gizmo->setEnabled(false);
                }
            }
            this->timeSinceLastUpdate = 1.0f;
        }
        else
        {
            this->timeSinceLastUpdate -= dt;
        }
    }

    Ogre::Vector3 EditorManager::calculateCenter(void)
    {
        // Calculate the center of all selected objects
        // this algorithmus is based on the arithmetic average
        Ogre::Vector3 cumulated = Ogre::Vector3::ZERO;
        auto selectedGameObjects = this->selectionManager->getSelectedGameObjects();
        int count = static_cast<int>(selectedGameObjects.size());

        if (0 == count)
        {
            return Ogre::Vector3::ZERO;
        }

        // A game object with a broken (NaN) position must not make the gizmo NaN too (gizmo invisible for the whole selection).
        int validCount = 0;
        for (const auto& entry : selectedGameObjects)
        {
            const Ogre::Vector3 position = entry.second.gameObject->getSceneNode()->getPosition();
            if (false == position.isNaN())
            {
                cumulated += position;
                validCount++;
            }
        }
        if (0 == validCount)
        {
            return Ogre::Vector3::ZERO;
        }

        Ogre::Vector3 center = cumulated / static_cast<Ogre::Real>(validCount);
        return std::move(center);
    }

    void EditorManager::setGizmoToGameObjectsCenter(void)
    {
        // Calculate the center to put the gizmo there
        this->gizmo->setPosition(this->calculateCenter());
        this->viewportGrid->setPosition(this->gizmo->getPosition());

        // Force correct gizmo orientation
        if (this->selectionManager->getSelectedGameObjects().size() == 1)
        {
            this->gizmo->setOrientation(this->selectionManager->getSelectedGameObjects().begin()->second.gameObject->getOrientation());
            this->viewportGrid->setOrientation(this->gizmo->getOrientation());
        }
        else
        {
            this->gizmo->setOrientation(Ogre::Quaternion::IDENTITY);
            this->viewportGrid->setOrientation(Ogre::Quaternion::IDENTITY);
        }

        this->boundingBoxSize = Ogre::Vector3::ZERO;
        this->selectedObjectsStartOffsets.clear();

        auto selectedGameObjects = this->selectionManager->getSelectedGameObjects();

        // Calculates the bounding box for grid movement, expressed along the GIZMO's
        // own local axes (not world-aligned) -- this must match the reference frame
        // that calculateGizmoGridTranslation() later rounds in, or a rotated selection
        // gets an inflated/wrong box size (classic rotated-AABB-in-world-space bug).
        Ogre::Vector3 minCorner(std::numeric_limits<Ogre::Real>::max(), std::numeric_limits<Ogre::Real>::max(), std::numeric_limits<Ogre::Real>::max());
        Ogre::Vector3 maxCorner(std::numeric_limits<Ogre::Real>::lowest(), std::numeric_limits<Ogre::Real>::lowest(), std::numeric_limits<Ogre::Real>::lowest());

        Ogre::Quaternion gizmoOrientationInverse = this->gizmo->getOrientation().Inverse();

        for (const auto& entry : selectedGameObjects)
        {
            // Selected: free a stale interpolation slot, so that gizmo, properties panel and undo/redo can move the game object, see releaseStaleNodeSlot
            if (false == this->isInSimulation)
            {
                releaseStaleNodeSlot(entry.second.gameObject);
            }

            Ogre::Matrix4 transformMatrix = entry.second.gameObject->getSceneNode()->_getFullTransform();

            for (unsigned int i = 0; i < entry.second.gameObject->getSceneNode()->numAttachedObjects(); ++i)
            {
                Ogre::MovableObject* obj = entry.second.gameObject->getSceneNode()->getAttachedObject(i);
                Ogre::Aabb localBox = obj->getLocalAabb();

                Ogre::Vector3 localMin = localBox.getMinimum();
                Ogre::Vector3 localMax = localBox.getMaximum();

                Ogre::Vector3 worldCorners[8];
                worldCorners[0] = transformMatrix * localMin;
                worldCorners[1] = transformMatrix * Ogre::Vector3(localMin.x, localMin.y, localMax.z);
                worldCorners[2] = transformMatrix * Ogre::Vector3(localMin.x, localMax.y, localMin.z);
                worldCorners[3] = transformMatrix * Ogre::Vector3(localMin.x, localMax.y, localMax.z);
                worldCorners[4] = transformMatrix * Ogre::Vector3(localMax.x, localMin.y, localMin.z);
                worldCorners[5] = transformMatrix * Ogre::Vector3(localMax.x, localMin.y, localMax.z);
                worldCorners[6] = transformMatrix * Ogre::Vector3(localMax.x, localMax.y, localMin.z);
                worldCorners[7] = transformMatrix * localMax;

                for (auto& corner : worldCorners)
                {
                    corner -= this->gizmo->getPosition();      // relative to gizmo position (unchanged)
                    corner = gizmoOrientationInverse * corner; // FIX: rotate into the gizmo's own local frame
                                                               // BEFORE enclosing, so a rotated selection
                                                               // doesn't inflate the axis-aligned extents
                    minCorner.makeFloor(corner);
                    maxCorner.makeCeil(corner);
                }
            }

            Ogre::Vector3 offset = entry.second.gameObject->getSceneNode()->getPosition() - this->gizmo->getPosition();
            this->selectedObjectsStartOffsets.emplace_back(offset);
        }

        // No attached object yet (e.g. a copied procedural object, its item is built later): no grid box instead of +-infinity.
        if (minCorner.x > maxCorner.x)
        {
            this->boundingBoxSize = Ogre::Vector3::ZERO;
        }
        else
        {
            this->boundingBoxSize = maxCorner - minCorner;
        }

#ifdef _DEBUG
        this->sceneManipulationCommandModule.debugCheckTransactionIntegrity();
#endif
    }

    Ogre::SceneManager* EditorManager::getSceneManager(void) const
    {
        return this->sceneManager;
    }

    Gizmo* EditorManager::getGizmo(void)
    {
        return this->gizmo;
    }

    SelectionManager* EditorManager::getSelectionManager(void) const
    {
        return this->selectionManager;
    }

    void EditorManager::setManipulationMode(EditorManager::eManipulationMode manipulationMode)
    {
        this->manipulationMode = manipulationMode;
        if (EDITOR_SELECT_MODE == this->manipulationMode || EDITOR_PICKER_MODE == this->manipulationMode || EDITOR_PLACE_MODE == this->manipulationMode || EDITOR_MESH_MODIFY_MODE == this->manipulationMode)
        {
            this->gizmo->setEnabled(false);
            this->isGizmoMoving = false;
        }
        else if (EDITOR_TERRAIN_MODIFY_MODE == this->manipulationMode || EDITOR_TERRAIN_SMOOTH_MODE == this->manipulationMode || EDITOR_TERRAIN_PAINT_MODE == this->manipulationMode)
        {
            auto terraGameObjectList = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromType(NOWA::TERRA);
            for (const auto& terraGameObjectPtr : terraGameObjectList)
            {
                if (nullptr != terraGameObjectPtr)
                {
                    auto terraCompPtr = NOWA::makeStrongPtr(terraGameObjectPtr->getComponent<TerraComponent>());
                    if (nullptr != terraCompPtr)
                    {
                        this->terraComponent = terraCompPtr.get();
                    }
                }
            }
        }
        else
        {
            this->gizmo->setPosition(this->calculateCenter());
            this->viewportGrid->setPosition(this->gizmo->getPosition());
            if (this->selectionManager->getSelectedGameObjects().size() == 1)
            {
                this->gizmo->setOrientation(this->selectionManager->getSelectedGameObjects().begin()->second.gameObject->getOrientation());
                this->viewportGrid->setOrientation(this->gizmo->getOrientation());
            }
            else
            {
                this->viewportGrid->setOrientation(Ogre::Quaternion::IDENTITY);
                this->gizmo->setOrientation(Ogre::Quaternion::IDENTITY);
            }
            this->gizmo->setEnabled(true);
            if (EDITOR_TRANSLATE_MODE == this->manipulationMode)
            {
                this->gizmo->changeToTranslateGizmo();
            }
            else if (EDITOR_SCALE_MODE == this->manipulationMode)
            {
                this->gizmo->changeToScaleGizmo();
            }
            else if (EDITOR_ROTATE_MODE1 == this->manipulationMode || EDITOR_ROTATE_MODE2 == this->manipulationMode)
            {
                this->gizmo->changeToRotateGizmo();
            }
        }
        if (this->manipulationMode != EDITOR_PLACE_MODE)
        {
            this->deactivatePlaceMode();
        }

        boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(this->manipulationMode));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);
    }

    EditorManager::eManipulationMode EditorManager::getManipulationMode(void) const
    {
        return this->manipulationMode;
    }

    void EditorManager::setPlaceMode(EditorManager::ePlaceMode placeMode)
    {
        this->placeMode = placeMode;
    }

    EditorManager::ePlaceMode EditorManager::getPlaceMode(void) const
    {
        return this->placeMode;
    }

    void EditorManager::setTranslateMode(EditorManager::eTranslateMode translateMode)
    {
        this->translateMode = translateMode;
    }

    EditorManager::eTranslateMode EditorManager::getTranslateMode(void) const
    {
        return this->translateMode;
    }

    void EditorManager::setCameraView(EditorManager::eCameraView cameraView)
    {
        this->cameraView = cameraView;
        switch (cameraView)
        {
        case EDITOR_CAMERA_VIEW_FRONT:
        {
            NOWA::GraphicsModule::getInstance()->setCameraOrientation(this->camera, Ogre::Quaternion(Ogre::Degree(0.0f), Ogre::Vector3::UNIT_Y));
            break;
        }
        case EDITOR_CAMERA_VIEW_TOP:
        {
            NOWA::GraphicsModule::getInstance()->setCameraOrientation(this->camera, Ogre::Quaternion(Ogre::Degree(270.0f), Ogre::Vector3::UNIT_X));
            break;
        }
        case EDITOR_CAMERA_VIEW_BACK:
        {
            NOWA::GraphicsModule::getInstance()->setCameraOrientation(this->camera, Ogre::Quaternion(Ogre::Degree(-180.0f), Ogre::Vector3::UNIT_Y));
            break;
        }
        case EDITOR_CAMERA_VIEW_BOTTOM:
        {
            NOWA::GraphicsModule::getInstance()->setCameraOrientation(this->camera, Ogre::Quaternion(Ogre::Degree(90.0f), Ogre::Vector3::UNIT_X));
            break;
        }
        case EDITOR_CAMERA_VIEW_LEFT:
        {
            NOWA::GraphicsModule::getInstance()->setCameraOrientation(this->camera, Ogre::Quaternion(Ogre::Degree(-90.0f), Ogre::Vector3::UNIT_Y));
            break;
        }
        case EDITOR_CAMERA_VIEW_RIGHT:
        {
            NOWA::GraphicsModule::getInstance()->setCameraOrientation(this->camera, Ogre::Quaternion(Ogre::Degree(90.0f), Ogre::Vector3::UNIT_Y));
            break;
        }
        }
    }

    EditorManager::eCameraView EditorManager::getCameraView(void) const
    {
        return this->cameraView;
    }

    void EditorManager::deactivatePlaceMode(void)
    {
        this->destroyTempPlaceMovableObjectNode();
        this->rotateFactor = 0.0f;

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->placeNode->setVisible(false);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "EditorManager::deactivatePlaceMode");

        // Delete the group
        for (size_t i = 0; i < this->groupGameObjectIds.size(); i++)
        {
            GameObjectPtr thisGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(std::get<0>(this->groupGameObjectIds[i]));
            AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObject(thisGameObjectPtr);
        }
        this->groupGameObjectIds.clear();
    }

    Ogre::Real EditorManager::getPlaceRotateAngle(void) const
    {
        return this->rotateFactor;
    }

    void EditorManager::setGridStep(Ogre::Real gridStep)
    {
        this->gridStep = gridStep;
        this->viewportGrid->setPerspectiveSize(this->gridStep);
    }

    Ogre::Real EditorManager::getGridStep(void) const
    {
        return this->gridStep;
    }

    void EditorManager::setViewportGridEnabled(bool enable)
    {
        this->viewportGrid->setEnabled(enable);
    }

    bool EditorManager::getViewportGridEnabled(void) const
    {
        return this->viewportGrid->getEnabled();
    }

    std::vector<unsigned long> EditorManager::getSelectedGameObjectIds(void)
    {
        // Work with ids instead of pointers for undo/redo, because pointer may become invalid when deleted via undo/redo
        std::vector<unsigned long> gameObjectIds(this->selectionManager->getSelectedGameObjects().size());
        unsigned int i = 0;
        for (auto it = this->selectionManager->getSelectedGameObjects().cbegin(); it != this->selectionManager->getSelectedGameObjects().cend(); ++it)
        {
            gameObjectIds[i++] = it->second.gameObject->getId();
        }
        return std::move(gameObjectIds);
    }

    std::vector<unsigned long> EditorManager::getAllGameObjectIds(void)
    {
        // Work with ids instead of pointers for undo/redo, because pointer may become invalid when deleted via undo/redo
        std::vector<unsigned long> gameObjectIds(AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects()->size());
        unsigned int i = 0;
        for (auto it = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects()->cbegin(); it != AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects()->cend(); ++it)
        {
            gameObjectIds[i++] = it->second->getId();
        }
        return std::move(gameObjectIds);
    }

    void EditorManager::startSimulation(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[EditorManager] Simulation started");

        // First activate any camera transform. Developer may change it e.g. in lua script on his desire
        NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(1.0f);
        NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(1.0f);

        this->isInSimulation = true;

        this->selectionManager->clearSelection();

        // Physics simulation will be corrupt!
        if (nullptr != AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt())
        {
            NOWA::AppStateManager::LogicCommand logicCommand = [this]()
            {
                AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt()->recover();
            };
            NOWA::AppStateManager::getSingletonPtr()->enqueueAndWait(std::move(logicCommand));
        }

        this->oldGameObjectDataList.clear();

        // Store the data from the selected game objects before any manipulation has been made
        for (auto it = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects()->cbegin(); it != AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects()->cend(); ++it)
        {
            GameObjectData gameObjectData;
            gameObjectData.oldPosition = it->second->getPosition();
            gameObjectData.oldOrientation = it->second->getOrientation();
            gameObjectData.oldScale = it->second->getSceneNode()->getScale();
            gameObjectData.gameObjectId = it->second->getId();
            this->oldGameObjectDataList.emplace_back(std::move(gameObjectData));

            // Call also final init, because e.g. buoyance etc. will connect at this point important data
            // Is done in connectGameObjects
            // it->second->connect();
        }

        AppStateManager::getSingletonPtr()->getGameObjectController()->start();

        std::vector<unsigned long> gameObjectIds = this->getAllGameObjectIds();
        if (gameObjectIds.size() > 0)
        {
            this->sceneManipulationCommandModule.pushCommand(std::make_shared<GameObjectManipulationUndoCommand>(this->oldGameObjectDataList, gameObjectIds));
        }
    }

    void EditorManager::stopSimulation(bool withUndo)
    {
        if (AppStateManager::getSingletonPtr()->getAppStatesCount() == 0)
        {
            return;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[EditorManager] Simulation stopped");

        this->isInSimulation = false;

        if (true == withUndo)
        {
            this->undo();
        }

        AppStateManager::getSingletonPtr()->getGameProgressModule()->stop();
        AppStateManager::getSingletonPtr()->getScriptEventManager()->destroyContent();
        AppStateManager::getSingletonPtr()->getOgreRecastModule()->stopSimulation();
        AppStateManager::getSingletonPtr()->getGameObjectController()->stop();

        // Attention: The snapshot of the simulation start (DesignState::simulate -> GameObjectController::snapshotGameObjects) was only restored,
        // when a Lua script called AppStateManager:getGameObjectController():undoAll() in its disconnect. A scene without that call (e.g. the cutscene
        // scenes with their own MainGameObject script) kept every value Lua had set at runtime (activated components, moved and hidden objects),
        // and saving the scene wrote them into the file. The editor restores it now by itself. Enqueued, so that it runs on the logic thread after
        // the disconnect, which stop() has just enqueued. A further undoAll() from Lua finds the undo stack empty and does nothing.
        if (true == withUndo)
        {
            NOWA::AppStateManager::LogicCommand undoCommand = []()
            {
                AppStateManager::getSingletonPtr()->getGameObjectController()->undoAll();
            };
            NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(undoCommand));
        }

        if (nullptr != AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt())
        {
            NOWA::AppStateManager::LogicCommand logicCommand = [this]()
            {
                AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt()->cleanUp();
            };
            NOWA::AppStateManager::getSingletonPtr()->enqueueAndWait(std::move(logicCommand));
        }

        // The shader cache (HlmsDiskCache + microcode cache) was only written when the scene was destroyed, i.e. when NOWA-Design was closed normally.
        // After a crash every shader compiled in this session was lost, and the next start compiled them again while playing (render hitches when
        // turning the camera). Now it is also written after every simulation run; saveHlmsDiskCache only writes the caches that changed.
        NOWA::GraphicsModule::RenderCommand saveShaderCacheCommand = []()
        {
            Core::getSingletonPtr()->saveHlmsDiskCache();
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(saveShaderCacheCommand), "EditorManager::stopSimulation::saveHlmsDiskCache");

        // Must be LAST: flush transform buffer -> scene nodes synchronously on
        // the render thread, so that the next startSimulation() snapshot via
        // getSceneNode()->getPosition() sees the undo'd positions, not the
        // last physics-written values that updateAllTransforms() left behind.
        /*NOWA::GraphicsModule::RenderCommand renderCommand = []()
        {
            NOWA::GraphicsModule::getInstance()->flushTransforms();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "EditorManager::stopSimulation::flushTransforms");*/
    }

    void EditorManager::snapshotSelectedGameObjects(void)
    {
        this->oldGameObjectDataList.clear();
        // Store the data from the selected game objects before any manipulation has been made
        for (auto it = this->selectionManager->getSelectedGameObjects().begin(); it != this->selectionManager->getSelectedGameObjects().end(); ++it)
        {
            GameObjectData gameObjectData;
            gameObjectData.oldPosition = it->second.gameObject->getPosition();
            gameObjectData.oldOrientation = it->second.gameObject->getOrientation();
            gameObjectData.oldScale = it->second.gameObject->getSceneNode()->getScale();
            this->oldGameObjectDataList.emplace_back(std::move(gameObjectData));
        }
    }

    void EditorManager::snapshotNewSelectedGameObjects(void)
    {
        // Work with ids instead of pointers for undo/redo, because pointer may become invalid when deleted via undo/redo
        std::vector<unsigned long> gameObjectIds = this->getSelectedGameObjectIds();
        if (gameObjectIds.size() > 0)
        {
            this->sceneManipulationCommandModule.pushCommand(std::make_shared<GameObjectManipulationUndoCommand>(this->oldGameObjectDataList, gameObjectIds));
            // Sent event that scene has been modified
            boost::shared_ptr<NOWA::EventDataSceneModified> eventDataSceneModified(new NOWA::EventDataSceneModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataSceneModified);
        }
    }

    void EditorManager::snapshotOldGameObjectAttribute(std::vector<GameObject*> gameObjects, const Ogre::String& attributeName)
    {
        this->oldGameObjectDataList.clear();
        for (size_t i = 0; i < gameObjects.size(); i++)
        {
            // Get the attribute name and get the attributes from the game objects and its value
            // make a copy for the old attribute for undo/redo
            GameObjectData gameObjectData;
            gameObjectData.gameObjectId = gameObjects[i]->getId();
            // A copy must be made, so that the value is not overriden
            NOWA::Variant* currentAttribute = gameObjects[i]->getAttribute(attributeName);
            // Old attribute must be the value before several values had been set to the same value, so get from each game object
            gameObjectData.oldAttribute = currentAttribute->clone();

            // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "snapshotGameObjectAttribute name: " + gameObjectData.oldAttribute->getName()
            // 	+ " old value: " + gameObjectData.oldAttribute->getOldString() + " new value: " + gameObjectData.newAttribute->getString());
            this->oldGameObjectDataList.emplace_back(std::move(gameObjectData));
        }
    }

    void EditorManager::snapshotOldGameObjectComponentAttribute(std::vector<GameObject*> gameObjects, std::vector<GameObjectComponent*> gameObjectComponts, const Ogre::String& attributeName)
    {
        this->oldGameObjectDataList.clear();
        for (size_t i = 0; i < gameObjects.size(); i++)
        {
            // Get the attribute name and get the attributes from the game objects and its value
            // make a copy for the old attribute for undo/redo
            GameObjectData gameObjectData;
            gameObjectData.gameObjectId = gameObjects[i]->getId();
            // A copy must be made, so that the value is not overriden
            NOWA::Variant* currentAttribute = gameObjectComponts[i]->getAttribute(attributeName);
            // Old attribute must be the value before several values had been set to the same value, so get from each game object
            gameObjectData.oldAttribute = currentAttribute->clone();
            gameObjectData.componentIndex = gameObjects[i]->getIndexFromComponent(gameObjectComponts[i]);

            // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "snapshotGameObjectAttribute name: " + gameObjectData.oldAttribute->getName()
            // 	+ " old value: " + gameObjectData.oldAttribute->getOldString() + " new value: " + gameObjectData.newAttribute->getString());
            this->oldGameObjectDataList.emplace_back(std::move(gameObjectData));
        }
    }

    void EditorManager::snapshotNewGameObjectAttribute(Variant* newAttribute)
    {
        for (size_t i = 0; i < this->oldGameObjectDataList.size(); i++)
        {
            this->oldGameObjectDataList[i].newAttribute = newAttribute->clone();
            // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "snapshotGameObjectAttribute name: " + gameObjectData.oldAttribute->getName()
            // 	+ " old value: " + gameObjectData.oldAttribute->getOldString() + " new value: " + gameObjectData.newAttribute->getString());
        }

        // Push the Command
        this->sceneManipulationCommandModule.pushCommand(std::make_shared<AttributeGameObjectUndoCommand>(this->oldGameObjectDataList));
        // Sent event that scene has been modified
        boost::shared_ptr<NOWA::EventDataSceneModified> eventDataSceneModified(new NOWA::EventDataSceneModified());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataSceneModified);
    }

    void EditorManager::snapshotNewGameObjectComponentAttribute(Variant* newAttribute)
    {
        for (size_t i = 0; i < this->oldGameObjectDataList.size(); i++)
        {
            this->oldGameObjectDataList[i].newAttribute = newAttribute->clone();
            // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "snapshotGameObjectAttribute name: " + gameObjectData.oldAttribute->getName()
            // 	+ " old value: " + gameObjectData.oldAttribute->getOldString() + " new value: " + gameObjectData.newAttribute->getString());
        }

        // Push the Command
        this->sceneManipulationCommandModule.pushCommand(std::make_shared<AttributeGameObjectComponentUndoCommand>(this->oldGameObjectDataList));
        // Sent event that scene has been modified
        boost::shared_ptr<NOWA::EventDataSceneModified> eventDataSceneModified(new NOWA::EventDataSceneModified());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataSceneModified);
    }

    void EditorManager::snapshotCameraPosition(void)
    {
        this->cameraCommandModule.pushCommand(std::make_shared<CameraPositionUndoCommand>(this->camera));
    }

    void EditorManager::snapshotCameraOrientation(void)
    {
        this->cameraCommandModule.pushCommand(std::make_shared<CameraOrientationUndoCommand>(this->camera));
    }

    void EditorManager::snapshotCameraTransform(void)
    {
        this->cameraCommandModule.pushCommand(std::make_shared<CameraTransformUndoCommand>(this->camera));
    }

    void EditorManager::snapshotTerraHeightMap(const std::vector<Ogre::uint16>& oldHeightData, const std::vector<Ogre::uint16>& newHeightData, unsigned long gameObjectId, bool isAdditionalUndo)
    {
        this->sceneManipulationCommandModule.pushCommand(std::make_shared<TerrainModifyUndoCommand>(oldHeightData, newHeightData, gameObjectId, isAdditionalUndo));
    }

    void EditorManager::snapshotTerraBlendMap(const std::vector<Ogre::uint8>& oldBlendWeightData, const std::vector<Ogre::uint8>& newBlendWeightData, unsigned long gameObjectId, bool isAdditionalUndo)
    {
        this->sceneManipulationCommandModule.pushCommand(std::make_shared<TerrainPaintUndoCommand>(oldBlendWeightData, newBlendWeightData, gameObjectId, isAdditionalUndo));
    }

    void EditorManager::snapshotRoadData(const std::vector<unsigned char>& oldRoadData, const std::vector<unsigned char>& newRoadData, unsigned long gameObjectId, bool isAdditionalUndo)
    {
        this->sceneManipulationCommandModule.pushCommand(std::make_shared<RoadModifyUndoCommand>(oldRoadData, newRoadData, gameObjectId, isAdditionalUndo));
    }

    void EditorManager::snapshotPlatformData(const std::vector<unsigned char>& oldPlatformData, const std::vector<unsigned char>& newPlatformData, unsigned long gameObjectId, bool isAdditionalUndo)
    {
        this->sceneManipulationCommandModule.pushCommand(std::make_shared<PlatformModifyUndoCommand>(oldPlatformData, newPlatformData, gameObjectId, isAdditionalUndo));
    }

    void EditorManager::snapshotBoundaryData(const std::vector<unsigned char>& oldBoundaryData, const std::vector<unsigned char>& newBoundaryData, unsigned long gameObjectId, bool isAdditionalUndo)
    {
        this->sceneManipulationCommandModule.pushCommand(std::make_shared<BoundaryModifyUndoCommand>(oldBoundaryData, newBoundaryData, gameObjectId, isAdditionalUndo));
    }

    void EditorManager::snapshotWallData(const std::vector<unsigned char>& oldWallData, const std::vector<unsigned char>& newWallData, unsigned long gameObjectId, bool isAdditionalUndo)
    {
        this->sceneManipulationCommandModule.pushCommand(std::make_shared<WallModifyUndoCommand>(oldWallData, newWallData, gameObjectId, isAdditionalUndo));
    }

    void EditorManager::handleTerraModifyEnd(EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataTerraModifyEnd> castEventData = boost::static_pointer_cast<NOWA::EventDataTerraModifyEnd>(eventData);

        GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(castEventData->getTerraCompId());

        if (nullptr != gameObjectPtr)
        {
            auto terraComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::TerraComponent>());
            if (nullptr != terraComponent)
            {
                this->snapshotTerraHeightMap(castEventData->getOldHeightData(), castEventData->getNewHeightData(), castEventData->getTerraCompId(), true);
            }
        }
    }

    void EditorManager::handleTerraPaintEnd(EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataTerraPaintEnd> castEventData = boost::static_pointer_cast<NOWA::EventDataTerraPaintEnd>(eventData);

        GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(castEventData->getTerraCompId());

        if (nullptr != gameObjectPtr)
        {
            auto terraComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::TerraComponent>());
            if (nullptr != terraComponent)
            {
                this->snapshotTerraBlendMap(castEventData->getOldDetailBlendData(), castEventData->getNewDetailBlendData(), castEventData->getTerraCompId(), true);
            }
        }
    }

    void EditorManager::handleRoadModifyEnd(EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataRoadModifyEnd> castEventData = boost::static_pointer_cast<NOWA::EventDataRoadModifyEnd>(eventData);

        GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(castEventData->getGameObjectId());

        if (nullptr != gameObjectPtr)
        {
            auto roadComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::RoadComponentBase>());
            if (nullptr != roadComponentBase)
            {
                this->snapshotRoadData(castEventData->getOldRoadData(), castEventData->getNewRoadData(), castEventData->getGameObjectId(), false);
            }
        }
    }

    void EditorManager::handlePlatformModifyEnd(EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataPlatformModifyEnd> castEventData = boost::static_pointer_cast<NOWA::EventDataPlatformModifyEnd>(eventData);

        GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(castEventData->getGameObjectId());

        if (nullptr != gameObjectPtr)
        {
            auto platformComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PlatformComponentBase>());
            if (nullptr != platformComponentBase)
            {
                this->snapshotPlatformData(castEventData->getOldPlatformData(), castEventData->getNewPlatformData(), castEventData->getGameObjectId(), false);
            }
        }
    }

    void EditorManager::handleBoundaryModifyEnd(EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataBoundaryModifyEnd> castEventData = boost::static_pointer_cast<NOWA::EventDataBoundaryModifyEnd>(eventData);

        GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(castEventData->getGameObjectId());

        if (nullptr != gameObjectPtr)
        {
            auto platformComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PlatformComponentBase>());
            if (nullptr != platformComponentBase)
            {
                this->snapshotBoundaryData(castEventData->getOldBoundaryData(), castEventData->getNewBoundaryData(), castEventData->getGameObjectId(), false);
            }
        }
    }

    void EditorManager::handleWallModifyEnd(EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataWallModifyEnd> castEventData = boost::static_pointer_cast<NOWA::EventDataWallModifyEnd>(eventData);

        GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(castEventData->getGameObjectId());

        if (nullptr != gameObjectPtr)
        {
            auto wallComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::WallComponentBase>());
            if (nullptr != wallComponentBase)
            {
                this->snapshotWallData(castEventData->getOldWallData(), castEventData->getNewWallData(), castEventData->getGameObjectId(), false);
            }
        }
    }

    void EditorManager::handleMeshEditModifyEnd(EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataMeshEditModifyEnd> castEventData = boost::static_pointer_cast<NOWA::EventDataMeshEditModifyEnd>(eventData);

        GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(castEventData->getGameObjectId());

        if (nullptr == gameObjectPtr)
        {
            return;
        }
        auto meshEditComponentBase = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::MeshEditComponentBase>());
        if (nullptr != meshEditComponentBase)
        {
            this->sceneManipulationCommandModule.pushCommand(std::make_shared<MeshEditUndoCommand>(castEventData->getOldData(), castEventData->getNewData(), castEventData->getGameObjectId()));
        }
    }

    void EditorManager::handlePlanetTerraModifyEnd(EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataPlanetTerraModifyEnd> castEventData = boost::static_pointer_cast<NOWA::EventDataPlanetTerraModifyEnd>(eventData);

        GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(castEventData->getGameObjectId());

        if (nullptr != gameObjectPtr)
        {
            auto planetTerraComponent = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PlanetTerraComponentBase>());
            if (nullptr != planetTerraComponent)
            {
                this->sceneManipulationCommandModule.pushCommand(std::make_shared<PlanetTerraModifyUndoCommand>(castEventData->getOldPlanetData(), castEventData->getNewPlanetData(), castEventData->getGameObjectId()));
            }
        }
    }

    void EditorManager::handleUndoTransactionBegin(EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataCommandTransactionBegin> castEventData = boost::static_pointer_cast<EventDataCommandTransactionBegin>(eventData);

        this->sceneManipulationCommandModule.beginTransaction(castEventData->getLabel());
    }

    void EditorManager::handleUndoTransactionEnd(EventDataPtr eventData)
    {
        this->sceneManipulationCommandModule.endTransaction();
    }

    void EditorManager::deleteGameObjects(const std::vector<unsigned long> gameObjectIds)
    {
        if (gameObjectIds.size() > 0)
        {
            this->sceneManipulationCommandModule.pushCommand(std::make_shared<DeleteGameObjectsUndoCommand>("", gameObjectIds));
            // Sent event that scene has been modified
            boost::shared_ptr<NOWA::EventDataSceneModified> eventDataSceneModified(new NOWA::EventDataSceneModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataSceneModified);
        }
    }

    void EditorManager::addComponent(const std::vector<unsigned long> gameObjectIds, const Ogre::String& componentClassName, bool newComponent)
    {
        if (gameObjectIds.size() > 0)
        {
            this->sceneManipulationCommandModule.pushCommand(std::make_shared<AddComponentUndoCommand>(gameObjectIds, componentClassName, newComponent));
            // Sent event that scene has been modified
            boost::shared_ptr<NOWA::EventDataSceneModified> eventDataSceneModified(new NOWA::EventDataSceneModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataSceneModified);
        }
    }

    void EditorManager::deleteComponent(const std::vector<unsigned long> gameObjectIds, unsigned int index)
    {
        if (gameObjectIds.size() > 0)
        {
            this->sceneManipulationCommandModule.pushCommand(std::make_shared<DeleteComponentUndoCommand>(gameObjectIds, index));
            // Sent event that scene has been modified
            boost::shared_ptr<NOWA::EventDataSceneModified> eventDataSceneModified(new NOWA::EventDataSceneModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataSceneModified);
        }
    }

    void EditorManager::cloneGameObjects(const std::vector<unsigned long> gameObjectIds)
    {
        if (gameObjectIds.size() > 0)
        {
            // Change to translate mode after cloned (true)
            this->sceneManipulationCommandModule.pushCommand(std::make_shared<CloneGameObjectsUndoCommand>(this, gameObjectIds));
            // Sent event that scene has been modified
            boost::shared_ptr<NOWA::EventDataSceneModified> eventDataSceneModified(new NOWA::EventDataSceneModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataSceneModified);
        }
    }

    void EditorManager::clearUndoRedoStack(void)
    {
        this->sceneManipulationCommandModule.clear();
    }

    void EditorManager::undo(void)
    {
        this->sceneManipulationCommandModule.undo();
        this->setGizmoToGameObjectsCenter();
    }

    void EditorManager::undoAll(void)
    {
        this->sceneManipulationCommandModule.undoAll();
        this->setGizmoToGameObjectsCenter();
    }

    void EditorManager::redo(void)
    {
        this->sceneManipulationCommandModule.redo();
        this->setGizmoToGameObjectsCenter();
    }

    bool EditorManager::canUndo(void)
    {
        return this->sceneManipulationCommandModule.canUndo();
    }

    bool EditorManager::canRedo(void)
    {
        return this->sceneManipulationCommandModule.canRedo();
    }

    void EditorManager::cameraUndo(void)
    {
        this->cameraCommandModule.undo();
    }

    void EditorManager::cameraRedo(void)
    {
        this->cameraCommandModule.redo();
    }

    bool EditorManager::canCameraUndo(void)
    {
        return this->cameraCommandModule.canUndo();
    }

    bool EditorManager::canCameraRedo(void)
    {
        return this->cameraCommandModule.canRedo();
    }

    void EditorManager::setUseUndoRedoForPicker(bool useUndoRedoForPicker)
    {
        this->useUndoRedoForPicker = useUndoRedoForPicker;
    }

    bool EditorManager::getUseUndoRedoForPicker(void) const
    {
        return this->useUndoRedoForPicker;
    }

    Ogre::Real EditorManager::getPickForce(void) const
    {
        return this->movePicker2->getPickForce();
    }

    void EditorManager::optimizeScene()
    {
        const auto gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects();

        for (auto it = gameObjects->begin(); it != gameObjects->end(); it++)
        {
            auto gameObject = it->second;

            // GameObjects with a NodeComponent never need to cast shadows.
            {
                auto nodeComponent = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::NodeComponent>());
                if (nullptr != nodeComponent)
                {
                    gameObject->setDynamic(false);
                    gameObject->setCastShadows(false);
                }
            }

            // GameObjects without any component are plain static geometry.
            if (true == gameObject->getComponents()->empty())
            {
                gameObject->setDynamic(false);
                continue;
            }

            {
                auto component = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::PhysicsArtifactComponent>());
                if (nullptr != component)
                {
                    gameObject->setDynamic(false);

                    Ogre::String meshName;

                    Ogre::Item* item = gameObject->getMovableObject<Ogre::Item>();
                    if (nullptr != item)
                    {
                        meshName = item->getMesh()->getName();
                    }
                    Ogre::FileInfoListPtr fileInfoList = nullptr;
                    try
                    {
                        Ogre::String meshResourceFolderName = Ogre::ResourceGroupManager::getSingleton().findGroupContainingResource(meshName);
                        fileInfoList = Ogre::FileInfoListPtr(Ogre::ResourceGroupManager::getSingletonPtr()->findResourceFileInfo(meshResourceFolderName, meshName));
                    }
                    catch (...)
                    {
                    }
                    if (nullptr != fileInfoList && false == fileInfoList->empty())
                    {
                        // Serialize collision hulls for biggers meshes
                        if (fileInfoList->at(0).uncompressedSize > 100000)
                        {
                            if (false == component->getSerialize())
                            {
                                component->setSerialize(true);
                            }
                        }
                    }

                    continue;
                }
            }

            auto component = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::PhysicsTerrainComponent>());
            if (nullptr != component)
            {
                // Serialize collision hull for terrain
                if (false == component->getSerialize())
                {
                    component->setSerialize(true);
                }
            }

            {
                auto component = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::JointComponent>());
                if (nullptr != component)
                {
                    if ("JointComponent" == component->getClassName())
                    {
                        gameObject->setDynamic(false);
                        continue;
                    }
                }
            }
        }

        boost::shared_ptr<NOWA::EventDataSceneModified> eventDataSceneModified(new NOWA::EventDataSceneModified());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataSceneModified);
    }

    void EditorManager::activateTestSelectedGameObjects(bool bActivate)
    {
        if (true == bActivate)
        {
            auto selectedGameObjects = this->selectionManager->getSelectedGameObjects();
            if (selectedGameObjects.size() > 0)
            {
                const auto allGameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects();

                for (auto it2 = allGameObjects->cbegin(); it2 != allGameObjects->cend(); ++it2)
                {
                    bool foundSelectedGameObject = false;
                    for (auto it = selectedGameObjects.cbegin(); it != selectedGameObjects.cend(); ++it)
                    {
                        if (it->second.gameObject->getId() == it2->second->getId())
                        {
                            foundSelectedGameObject = true;

                            break;
                        }
                    }

                    if (false == foundSelectedGameObject)
                    {
                        const auto gameObjectComponents = it2->second->getComponents();
                        std::vector<bool> activatedParts(gameObjectComponents->size());

                        for (size_t i = 0; i < gameObjectComponents->size(); i++)
                        {
                            auto component = std::get<COMPONENT>(gameObjectComponents->at(i)).get();
                            // Store if it was activated before
                            activatedParts[i] = component->isActivated();
                            // Deactivate the component
                            Variant* activated = component->getAttribute("Activated");
                            if (nullptr != activated)
                            {
                                activated->setValue(false);
                            }
                        }

                        this->oldActivatedMap.emplace(it2->second->getId(), activatedParts);
                    }
                }
            }
        }
        else
        {
            for (auto it = this->oldActivatedMap.begin(); it != this->oldActivatedMap.end(); ++it)
            {
                auto gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(it->first);
                if (nullptr != gameObjectPtr)
                {
                    const auto gameObjectComponents = gameObjectPtr->getComponents();

                    for (size_t i = 0; i < gameObjectComponents->size(); i++)
                    {
                        auto component = std::get<COMPONENT>(gameObjectComponents->at(i)).get();
                        // Set old activated state
                        Variant* activated = component->getAttribute("Activated");
                        if (nullptr != activated)
                        {
                            activated->setValue(it->second[i]);
                        }
                    }
                }
            }

            this->oldActivatedMap.clear();
        }
    }

}; // namespace end
