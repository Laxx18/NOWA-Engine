#include "NOWAPrecompiled.h"
#include "ThirdPersonOcclusionCamera.h"
#include "OgreTimer.h"
#include "gameobject/GameObjectComponent.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsComponent.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "modules/GraphicsModule.h"
#include "utilities/MathHelper.h"

#include "OgreNewt_Body.h"
#include "OgreNewt_CollisionPrimitives.h"
#include "OgreNewt_ConvexCast.h"
#include "OgreNewt_RayCast.h"
#include "OgreNewt_World.h"

namespace
{
    /**
     * @brief True if body's owning GameObject's id matches ignoreGameObjectId.
     *        Compares by GameObject ID rather than scene node name OR pointer
     *        identity - both prior approaches were fragile: a cached SceneNode
     *        pointer can go stale if the node is ever recreated after construction,
     *        and a node NAME can be changed at any time in NOWA-Design, silently
     *        breaking the exclusion. A GameObject's id is permanent for its entire
     *        lifetime and never editable from the editor, so this cannot regress the
     *        same way twice. Mirrors the established pattern already used elsewhere
     *        in this codebase (see PhysicsBuoyancyComponent's trigger callback):
     *        OgreNewt::any_cast<PhysicsComponent*>(body->getUserData()) ->
     *        getOwner() -> getId(). any_cast throws on a type mismatch (e.g. a body
     *        with no PhysicsComponent userData at all), so this is wrapped in
     *        try/catch, matching PhysicsActiveComponent::getFixedContactToDirection's
     *        own handling of the same call.
     */
    bool isPlayerBody(OgreNewt::Body* body, unsigned long ignoreGameObjectId)
    {
        if (nullptr == body || 0 == ignoreGameObjectId)
        {
            return false;
        }
        try
        {
            NOWA::PhysicsComponent* hitPhysicsComponent = OgreNewt::any_cast<NOWA::PhysicsComponent*>(body->getUserData());
            if (nullptr != hitPhysicsComponent)
            {
                NOWA::GameObjectPtr hitGameObjectPtr = hitPhysicsComponent->getOwner();
                if (nullptr != hitGameObjectPtr && hitGameObjectPtr->getId() == ignoreGameObjectId)
                {
                    return true;
                }
            }
        }
        catch (...)
        {
            // getUserData() did not hold a PhysicsComponent* - not the player, not an error.
        }
        return false;
    }

    /**
     * @brief True if body's owning GameObject carries the given tag name. Used to let a
     *        camera look through a whole group of objects, e.g. the walkable rooms and
     *        hull of a big spaceship whose flight body is the camera target: the probe
     *        origin lies inside the ship, so every ray hit the hull from inside and
     *        pulled the camera into the ship. Empty tag name = nothing ignored.
     */
    bool isIgnoredTagBody(OgreNewt::Body* body, const Ogre::String& ignoreTagName)
    {
        if (nullptr == body || true == ignoreTagName.empty())
        {
            return false;
        }
        try
        {
            NOWA::PhysicsComponent* hitPhysicsComponent = OgreNewt::any_cast<NOWA::PhysicsComponent*>(body->getUserData());
            if (nullptr != hitPhysicsComponent)
            {
                NOWA::GameObjectPtr hitGameObjectPtr = hitPhysicsComponent->getOwner();
                if (nullptr != hitGameObjectPtr && hitGameObjectPtr->getTagName() == ignoreTagName)
                {
                    return true;
                }
            }
        }
        catch (...)
        {
            // getUserData() did not hold a PhysicsComponent* - no tag, not an error.
        }
        return false;
    }

    /**
     * @brief Sphere sweep that excludes the player's own body AND Terra specifically.
     *        Sweeping against Terra crashes inside Newton Dynamics 4's own continuous
     *        collision code (ndShapeConvexPolygon::GenerateConvexCap reading past the
     *        end of m_adjacentFaceEdgeNormalIndex for certain welded terrain faces) -
     *        a bug in the physics engine, not in this calling code. Terra is checked
     *        separately via OcclusionRaycast below instead.
     *
     *        Must use the zero-arg BasicConvexcast() base constructor and call go()
     *        from inside THIS class's own constructor body, not via the base class's
     *        other constructor (which calls go() during base construction, before this
     *        class's vtable is active - userPreFilterCallback would silently dispatch
     *        to the base implementation instead of this override).
     */
    class OcclusionConvexcast : public OgreNewt::BasicConvexcast
    {
    public:
        OcclusionConvexcast(const OgreNewt::World* world, const OgreNewt::CollisionPtr& shape, const Ogre::Vector3& startpt, const Ogre::Quaternion& orientation, const Ogre::Vector3& endpt, int maxContactsCount, int threadIndex,
            OgreNewt::Body* ignoreBody, unsigned long ignoreGameObjectId, const Ogre::String& ignoreTagName, bool debugLog) :
            OgreNewt::BasicConvexcast(),
            mIgnoreGameObjectId(ignoreGameObjectId),
            mIgnoreTagName(ignoreTagName),
            bDebugLog(debugLog)
        {
            this->setIgnoreBody(ignoreBody);
            this->go(world, shape, startpt, orientation, endpt, maxContactsCount, threadIndex);
        }

        bool userPreFilterCallback(OgreNewt::Body* body) override
        {
            if (false == OgreNewt::BasicConvexcast::userPreFilterCallback(body))
            {
                return false;
            }

            // Second, independent exclusion path for the player's own body -
            // does NOT depend on ignoreBody (the body pointer passed to
            // setIgnoreBody()) being correctly wired. this->mIgnoreGameObjectId is the
            // player's GameObject id, permanent for its whole lifetime and never
            // editable from NOWA-Design - see isPlayerBody()'s comment for why this
            // replaced both an earlier pointer-based and name-based attempt, neither
            // of which held up. So this cannot silently become a no-op the way the
            // body-pointer path apparently has been - see the class comment in the
            // header for the diagnosis (resultDistance pulled in to ~half spring
            // length, hitBody consistently the player's
            // own character name, every single probe).
            if (true == isPlayerBody(body, this->mIgnoreGameObjectId))
            {
                return false;
            }

            // Objects with the ignore tag name (e.g. the rooms and hull of a big ship around the camera target)
            if (true == isIgnoredTagBody(body, this->mIgnoreTagName))
            {
                return false;
            }

            if (true == this->bDebugLog)
            {
                Ogre::String nodeName = "<no node>";
                if (nullptr != body && nullptr != body->getOgreNode())
                {
                    nodeName = body->getOgreNode()->getName();
                }
                // Logs the ACTUAL filter result, not just that the body was
                // considered - "testing against" alone doesn't prove whether the
                // exclusion logic said yes or no, only that Newton evaluated it.
                bool wouldExcludeAsPlayer = isPlayerBody(body, this->mIgnoreGameObjectId);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[OcclusionConvexcast] testing against body node='" + nodeName + "' isPlayerBody=" + Ogre::StringConverter::toString(wouldExcludeAsPlayer));
            }

            // Exclude HeightField (Terra) AND TreeCollision (e.g. a house with
            // interior) - both are genuine, already-existing OgreNewt accessors via
            // Body::getCollisionPrimitiveType(), not a guess at Newton internals or a
            // dynamic_cast against a wrapper class. Confirmed via
            // PhysicsComponent::createHeightFieldCollision(): Terra's collision is a
            // heightfield (ndShapeHeightfield), a different Newton shape class than
            // TreeCollision's static-mesh BVH (ndShapeStatic_bvh), yet both trigger the
            // identical GenerateConvexCap crash - meaning Newton routes both through
            // the same generic "convex vs polygon soup, continuous" contact code
            // internally. TreeCollision is excluded defensively here even though only
            // Terra has been confirmed to crash so far - any house using TreeCollision
            // is built on the same underlying shape category and should be expected to
            // crash the same way the moment the camera sweeps near one.
            if (nullptr != body)
            {
                OgreNewt::CollisionPrimitiveType primType = body->getCollisionPrimitiveType();
                if (OgreNewt::HeighFieldPrimitiveType == primType || OgreNewt::TreeCollisionPrimitiveType == primType)
                {
                    return false;
                }
            }

            return true;
        }

    private:
        unsigned long mIgnoreGameObjectId;
        const Ogre::String& mIgnoreTagName;
        bool bDebugLog;
    };

    /**
     * @brief Plain raycast excluding only the player's own body - used specifically to
     *        catch Terra (which OcclusionConvexcast above deliberately skips). A plain
     *        raycast does not go through Newton's continuous convex-vs-polygon-soup
     *        code, so it does not exercise the crash above. Same zero-arg-base-then-
     *        go()-in-body constructor pattern as OcclusionConvexcast, for the same
     *        virtual-dispatch-during-construction reason.
     */
    class OcclusionRaycast : public OgreNewt::BasicRaycast
    {
    public:
        OcclusionRaycast(const OgreNewt::World* world, const Ogre::Vector3& startpt, const Ogre::Vector3& endpt, bool sorted, OgreNewt::Body* ignoreBody, unsigned long ignoreGameObjectId, const Ogre::String& ignoreTagName, bool debugLog) :
            mIgnoreBody(ignoreBody),
            mIgnoreGameObjectId(ignoreGameObjectId),
            mIgnoreTagName(ignoreTagName),
            bDebugLog(debugLog)
        {
            this->go(world, startpt, endpt, sorted);
        }

        bool userPreFilterCallback(OgreNewt::Body* body) override
        {
            bool wouldExcludeAsPlayer = isPlayerBody(body, this->mIgnoreGameObjectId);

            // This log was missing before - the convex sweep's candidates were all
            // visible but the raycast's were not, which is exactly why "Lexy_0" showed
            // up as the final hitBody with no way to see where it actually came from.
            // Now logs the ACTUAL filter result (isPlayerBody=), not just that the
            // body was considered - that distinction matters: if this prints true for
            // Lexy_0 and it STILL ends up as the final hitBody, the bug is not in this
            // comparison logic at all, it is in whether the underlying Newton/OgreNewt
            // raycast actually honors userPreFilterCallback's return value.
            if (true == this->bDebugLog)
            {
                Ogre::String nodeName = "<no node>";
                if (nullptr != body && nullptr != body->getOgreNode())
                {
                    nodeName = body->getOgreNode()->getName();
                }
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[OcclusionRaycast] testing against body node='" + nodeName + "' isPlayerBody=" + Ogre::StringConverter::toString(wouldExcludeAsPlayer));
            }

            if (nullptr != this->mIgnoreBody && body == this->mIgnoreBody)
            {
                return false;
            }
            // Same independent GameObject-id-based fallback as OcclusionConvexcast -
            // see isPlayerBody()'s comment for why this is needed in addition to the
            // body-pointer check.
            if (true == wouldExcludeAsPlayer)
            {
                return false;
            }
            // Objects with the ignore tag name (e.g. the rooms and hull of a big ship around the camera target)
            if (true == isIgnoredTagBody(body, this->mIgnoreTagName))
            {
                return false;
            }
            return true;
        }

    private:
        bool bDebugLog;
        OgreNewt::Body* mIgnoreBody;
        unsigned long mIgnoreGameObjectId;
        const Ogre::String& mIgnoreTagName;
    };
}

namespace NOWA
{
    ThirdPersonOcclusionCamera::ThirdPersonOcclusionCamera(unsigned int id, Ogre::SceneNode* sceneNode, OgreNewt::World* ogreNewt, const Ogre::Vector3& defaultDirection, const Ogre::Vector3& offsetPosition, const Ogre::Vector3& lookAtOffset,
        Ogre::Real cameraSpring, Ogre::Real cameraFriction, Ogre::Real cameraSpringLength) :
        BaseCamera(id, 0.0f, 0.0f, 0.0f, defaultDirection),
        sceneNode(sceneNode),
        ogreNewt(ogreNewt),
        offsetPosition(offsetPosition),
        lookAtOffset(lookAtOffset),
        cameraSpring(cameraSpring),
        cameraFriction(cameraFriction),
        cameraSpringLength(cameraSpringLength),
        physicsBody(nullptr),
        ignoreGameObjectId(0),
        probeRadius(0.25f),
        skinMargin(0.4f),
        minDistance(0.5f),
        releaseSmoothValue(0.85f),
        pullInSmoothValue(20.0f),
        currentCollisionDistance(cameraSpringLength),
        firstOcclusionSample(true),
        internalSpringPosition(Ogre::Vector3::ZERO),
        firstSpringSample(true),
        lastProbedOrigin(Ogre::Vector3::ZERO),
        lastProbedTarget(Ogre::Vector3::ZERO),
        lastProbeResultDistance(cameraSpringLength),
        hasProbedOnce(false),
        probeCacheEpsilon(0.01f),
        occlusionMaxSpeed(100.0f),
        lastFrameOrigin(Ogre::Vector3::ZERO),
        hasFrameOrigin(false),
        probeOriginLift(0.5f),
        bShowDebugData(false)
    {
    }

    ThirdPersonOcclusionCamera::~ThirdPersonOcclusionCamera()
    {
        this->sceneNode = nullptr;
    }

    void ThirdPersonOcclusionCamera::rebuildProbeShape(void)
    {
        if (nullptr == this->ogreNewt)
        {
            return;
        }

        OgreNewt::CollisionPrimitives::Ellipsoid* col = new OgreNewt::CollisionPrimitives::Ellipsoid(this->ogreNewt, Ogre::Vector3(this->probeRadius, this->probeRadius, this->probeRadius), 0);
        this->probeShape = OgreNewt::CollisionPtr(col);
    }

    void ThirdPersonOcclusionCamera::onSetData(void)
    {
        BaseCamera::onSetData();

        this->firstTimeMoveValueSet = true;
        this->firstOcclusionSample = true;
        this->firstSpringSample = true;
        this->currentCollisionDistance = this->cameraSpringLength;
        this->hasProbedOnce = false;
        this->hasFrameOrigin = false;

        if (nullptr != this->sceneNode)
        {
            GraphicsModule::getInstance()->setCameraTransform(this->camera, this->sceneNode->_getDerivedPositionUpdated(), this->sceneNode->_getDerivedOrientationUpdated());
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ThirdPersonOcclusionCamera]: Warning cannot use the game object component for init positioning of the camera, since it is NULL.");
        }
        NOWA::GraphicsModule::getInstance()->removeTrackedCamera(this->camera);

        this->rebuildProbeShape();
    }

    void ThirdPersonOcclusionCamera::onClearData(void)
    {
        NOWA::GraphicsModule::getInstance()->removeTrackedCamera(this->camera);
        this->probeShape.reset();
    }

    void ThirdPersonOcclusionCamera::snapToTarget(void)
    {
        if (nullptr == this->sceneNode)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ThirdPersonOcclusionCamera]: Warning cannot snap camera to target, sceneNode is NULL.");
            return;
        }

        // One-time hard snap: camera transform = target's current transform, exactly
        // like onSetData() does at initial setup. Needed after takeoff because the
        // ship's orientation is set instantly (requestTakeoff), but the camera's
        // internalSpringPosition/currentCollisionDistance/occlusion cache are all
        // persistent members that otherwise keep easing from their stale pre-takeoff
        // values -- which is what reads as "camera stays tilted" for a few frames.
        GraphicsModule::getInstance()->updateCameraTransform(this->camera, this->sceneNode->_getDerivedPositionUpdated(), this->sceneNode->_getDerivedOrientationUpdated());

        this->firstSpringSample = true;    // moveCamera() will re-read internalSpringPosition from the just-snapped camera->getPosition()
        this->firstOcclusionSample = true; // don't ease currentCollisionDistance in from the old value
        this->currentCollisionDistance = this->cameraSpringLength;
        this->hasProbedOnce = false; // discard the stale occlusion-probe cache (lastProbedOrigin/Target)
        this->hasFrameOrigin = false;
    }

    void ThirdPersonOcclusionCamera::setOffsetPosition(const Ogre::Vector3& offsetPosition)
    {
        this->offsetPosition = offsetPosition;
    }

    void ThirdPersonOcclusionCamera::setCameraSpring(Ogre::Real cameraSpring)
    {
        this->cameraSpring = cameraSpring;
    }

    void ThirdPersonOcclusionCamera::setCameraFriction(Ogre::Real cameraFriction)
    {
        this->cameraFriction = cameraFriction;
    }

    void ThirdPersonOcclusionCamera::setCameraSpringLength(Ogre::Real cameraSpringLength)
    {
        this->cameraSpringLength = cameraSpringLength;
    }

    void ThirdPersonOcclusionCamera::setLookAtOffset(const Ogre::Vector3& lookAtOffset)
    {
        this->lookAtOffset = lookAtOffset;
    }

    void ThirdPersonOcclusionCamera::setPhysicsBody(OgreNewt::Body* physicsBody)
    {
        this->physicsBody = physicsBody;
    }

    void ThirdPersonOcclusionCamera::setIgnoreGameObjectId(unsigned long ignoreGameObjectId)
    {
        this->ignoreGameObjectId = ignoreGameObjectId;
    }

    void ThirdPersonOcclusionCamera::setIgnoreTagName(const Ogre::String& ignoreTagName)
    {
        this->ignoreTagName = ignoreTagName;
        // Cached probe result may have been taken with the old filter
        this->hasProbedOnce = false;
    }

    const Ogre::String& ThirdPersonOcclusionCamera::getIgnoreTagName(void) const
    {
        return this->ignoreTagName;
    }

    void ThirdPersonOcclusionCamera::setProbeRadius(Ogre::Real probeRadius)
    {
        this->probeRadius = probeRadius;
        if (nullptr != this->probeShape)
        {
            this->rebuildProbeShape();
        }
    }

    void ThirdPersonOcclusionCamera::setSkinMargin(Ogre::Real skinMargin)
    {
        this->skinMargin = skinMargin;
    }

    void ThirdPersonOcclusionCamera::setMinDistance(Ogre::Real minDistance)
    {
        this->minDistance = minDistance;
    }

    void ThirdPersonOcclusionCamera::setReleaseSmoothValue(Ogre::Real releaseSmoothValue)
    {
        this->releaseSmoothValue = releaseSmoothValue;
    }

    void ThirdPersonOcclusionCamera::setPullInSmoothValue(Ogre::Real pullInSmoothValue)
    {
        this->pullInSmoothValue = pullInSmoothValue;
    }

    void ThirdPersonOcclusionCamera::setProbeCacheEpsilon(Ogre::Real probeCacheEpsilon)
    {
        this->probeCacheEpsilon = probeCacheEpsilon;
    }

    void ThirdPersonOcclusionCamera::setOcclusionMaxSpeed(Ogre::Real occlusionMaxSpeed)
    {
        this->occlusionMaxSpeed = occlusionMaxSpeed;
    }

    Ogre::Real ThirdPersonOcclusionCamera::getOcclusionMaxSpeed(void) const
    {
        return this->occlusionMaxSpeed;
    }

    void ThirdPersonOcclusionCamera::setProbeOriginLift(Ogre::Real probeOriginLift)
    {
        this->probeOriginLift = probeOriginLift;
    }

    Ogre::Real ThirdPersonOcclusionCamera::getProbeOriginLift(void) const
    {
        return this->probeOriginLift;
    }

    void ThirdPersonOcclusionCamera::setShowDebugData(bool showDebugData)
    {
        this->bShowDebugData = showDebugData;
    }

    void ThirdPersonOcclusionCamera::moveCamera(Ogre::Real dt)
    {
        if (nullptr == this->sceneNode)
        {
            return;
        }

        Ogre::Vector3 gravityDir = this->gravityDirection;
        if (gravityDir.isZeroLength())
        {
            gravityDir = Ogre::Vector3::NEGATIVE_UNIT_Y;
        }
        Ogre::Vector3 localUp = -gravityDir.normalisedCopy();

        Ogre::Vector3 playerPosition;
        Ogre::Quaternion playerOrientation;

        if (nullptr != this->physicsBody)
        {
            playerPosition = this->physicsBody->getPosition();
            playerOrientation = this->physicsBody->getOrientation();
        }
        else
        {
            playerPosition = this->sceneNode->_getDerivedPositionUpdated();
            playerOrientation = this->sceneNode->_getDerivedOrientationUpdated();
        }

        if (true == this->firstSpringSample)
        {
            this->internalSpringPosition = this->camera->getPosition();
            this->firstSpringSample = false;
        }
        Ogre::Vector3 cameraPosition = this->internalSpringPosition;

        // Ogre::Vector3 cameraPosition = this->camera->getPosition();

        // Stable horizontal basis around the local up (gravity) direction. For world up = Y this is exactly X/Z.
        Ogre::Vector3 worldRef2 = (Ogre::Math::Abs(localUp.dotProduct(Ogre::Vector3::UNIT_Z)) < 0.9f) ? Ogre::Vector3::UNIT_Z : Ogre::Vector3::UNIT_X;
        Ogre::Vector3 stableRight = localUp.crossProduct(worldRef2).normalisedCopy();
        Ogre::Vector3 stableForward = stableRight.crossProduct(localUp).normalisedCopy();

        // The look at offset is meant relative to the local up, so that on a planet it still points away from the ground.
        const Ogre::Vector3 playerBasePosition = playerPosition;
        playerPosition += stableRight * this->lookAtOffset.x + localUp * this->lookAtOffset.y + stableForward * this->lookAtOffset.z;

        Ogre::Vector3 camForward = playerOrientation * this->defaultDirection;
        camForward = camForward - camForward.dotProduct(localUp) * localUp;
        if (camForward.squaredLength() < 1e-6f)
        {
            Ogre::Vector3 worldRef = (Ogre::Math::Abs(localUp.dotProduct(Ogre::Vector3::UNIT_Z)) < 0.9f) ? Ogre::Vector3::UNIT_Z : Ogre::Vector3::UNIT_X;
            camForward = worldRef - worldRef.dotProduct(localUp) * localUp;
        }
        camForward.normalise();

        Ogre::Vector3 camRight = localUp.crossProduct(camForward);
        camRight.normalise();

        // Slope: walking downhill, the ground behind the player is higher than his feet. The offset was measured along the local up only, so the camera
        // sank into the slope behind him and the occlusion pulled it over the ground to his feet. The ground normal below the player gives the slope
        // pitch along the look direction; downhill the whole offset (height, distance behind, spring) is turned by that pitch around camRight, so the
        // camera stays the same height above the slope and sees the player more from above. Uphill nothing changes (that view is fine).
        // The camera spring smooths the target, so no own smoothing is needed.
        Ogre::Quaternion slopeRotation = Ogre::Quaternion::IDENTITY;
        if (nullptr != this->ogreNewt)
        {
            // Tune: steepest slope that is followed, and from how much tilt on (plants or a stone under the feet give small wobbles).
            const Ogre::Real maxSlopeFollowDegrees = 45.0f;
            const Ogre::Real minSlopeFollowDegrees = 3.0f;
            // A hit whose normal is tilted more than this against the local up is a trunk or a wall, not the ground.
            const Ogre::Real maxGroundTiltDegrees = 60.0f;

            const Ogre::Vector3 slopeRayStart = playerBasePosition + localUp * 1.0f;
            const Ogre::Vector3 slopeRayEnd = playerBasePosition - localUp * 3.0f;
            OcclusionRaycast slopeRay(this->ogreNewt, slopeRayStart, slopeRayEnd, true, this->physicsBody, this->ignoreGameObjectId, this->ignoreTagName, false);
            OgreNewt::BasicRaycast::BasicRaycastInfo slopeInfo = slopeRay.getFirstHit();
            if (nullptr != slopeInfo.getBody())
            {
                Ogre::Vector3 groundNormal = slopeInfo.getNormal();
                if (groundNormal.squaredLength() > 1e-6f)
                {
                    groundNormal.normalise();
                    const Ogre::Real normalUp = groundNormal.dotProduct(localUp);
                    if (normalUp >= Ogre::Math::Cos(Ogre::Degree(maxGroundTiltDegrees)))
                    {
                        // Positive: the ground falls away in front of the player (he walks downhill), so it rises behind him where the camera is.
                        const Ogre::Real normalForward = groundNormal.dotProduct(camForward);
                        Ogre::Real slopeDegrees = Ogre::Math::ATan2(normalForward, normalUp).valueDegrees();
                        if (slopeDegrees > minSlopeFollowDegrees)
                        {
                            slopeDegrees = std::min(slopeDegrees, maxSlopeFollowDegrees);
                            // A positive angle around camRight (= localUp x camForward) turns the backward direction up towards the local up.
                            slopeRotation = Ogre::Quaternion(Ogre::Degree(slopeDegrees), camRight);
                        }
                    }
                }
            }
        }

        Ogre::Vector3 localOffset = slopeRotation * (camRight * this->offsetPosition.x + localUp * this->offsetPosition.y + (-camForward) * this->offsetPosition.z);

        Ogre::Vector3 direction = cameraPosition - playerPosition;
        Ogre::Vector3 directionH = direction - direction.dotProduct(localUp) * localUp;
        // Angle measured in the stable basis (not in world x/z), so that offsetXZ below points back to the camera also when local up is not world Y (planets).
        Ogre::Radian angle = Ogre::Math::ATan2(directionH.dotProduct(stableForward), directionH.dotProduct(stableRight));

        Ogre::Vector3 offsetXZ = Ogre::Math::Cos(angle) * stableRight + Ogre::Math::Sin(angle) * stableForward;

        Ogre::Vector3 targetPosition = playerPosition + slopeRotation * (offsetXZ * this->cameraSpringLength) + localOffset;

        Ogre::Vector3 velocityVector = (targetPosition - cameraPosition) * this->cameraSpring;
        velocityVector *= this->cameraFriction;

        Ogre::Vector3 tVector = slopeRotation * (-camForward * this->cameraSpringLength);
        Ogre::Vector3 supportTarget = playerPosition + tVector + localOffset;

        Ogre::Vector3 vVector = (supportTarget - cameraPosition) * this->cameraSpring * this->moveCameraWeight;
        vVector *= this->cameraFriction;

        Ogre::Vector3 totalDisplacement = velocityVector + vVector;
        Ogre::Vector3 idealPositionVector = cameraPosition + totalDisplacement;

        this->internalSpringPosition = idealPositionVector;

        // ---------------------------------------------------------------
        // Occlusion
        // ---------------------------------------------------------------
        // Lifted so the probe sphere (radius = probeRadius) doesn't start already
        // overlapping an interior floor mesh directly under the player's feet --
        // unlike Terra, Dungeon_0's floor is a normal mesh and IS tested by the
        // sweep, so an unlifted origin standing at ground level reported t≈0 on
        // every frame, collapsing the camera to minDistance (the player's feet).
        Ogre::Vector3 castOrigin = playerPosition + localUp * this->probeOriginLift;
        Ogre::Vector3 castVector = idealPositionVector - castOrigin;
        Ogre::Real desiredDistance = castVector.length();
        Ogre::Vector3 finalPositionVector = idealPositionVector;
        // True if an obstacle is closer than minDistance, so the camera at minDistance may be inside the ground (steep slope behind the player).
        bool blockedClose = false;

        if (desiredDistance > 1e-4f)
        {
            Ogre::Vector3 castDir = castVector / desiredDistance;

            Ogre::Real cameraSpeed = 0.0f;
            if (nullptr != this->physicsBody)
            {
                cameraSpeed = this->physicsBody->getVelocity().length();
            }
            else if (true == this->hasFrameOrigin && dt > 1e-6f)
            {
                cameraSpeed = (castOrigin - this->lastFrameOrigin).length() / dt;
            }
            this->lastFrameOrigin = castOrigin;
            this->hasFrameOrigin = true;

            bool speedExceeded = cameraSpeed > this->occlusionMaxSpeed;

            Ogre::Real targetDistance = desiredDistance;
            bool shouldRecast = true;
            Ogre::String recastReason = "recast";

            // --- DIAGNOSTIC ONLY: what the cache currently holds, and how far the
            // cache-vs-current origin/target actually are, BEFORE we decide anything.
            // This does not change behavior - it only logs.
            if (true == this->bShowDebugData && true == this->hasProbedOnce)
            {
                const Ogre::Real diagOriginDeltaSq = (castOrigin - this->lastProbedOrigin).squaredLength();
                const Ogre::Real diagTargetDeltaSq = (idealPositionVector - this->lastProbedTarget).squaredLength();
                const Ogre::Real diagEpsilonSq = this->probeCacheEpsilon * this->probeCacheEpsilon;
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ThirdPersonOcclusionCamera] CACHECHECK originDeltaSq=" + Ogre::StringConverter::toString(diagOriginDeltaSq) +
                                                                                        " targetDeltaSq=" + Ogre::StringConverter::toString(diagTargetDeltaSq) + " epsilonSq=" + Ogre::StringConverter::toString(diagEpsilonSq) +
                                                                                        " wouldSkip=" + Ogre::StringConverter::toString(diagOriginDeltaSq < diagEpsilonSq && diagTargetDeltaSq < diagEpsilonSq) +
                                                                                        " cachedResult=" + Ogre::StringConverter::toString(this->lastProbeResultDistance) + " desiredDistanceNow=" + Ogre::StringConverter::toString(desiredDistance) +
                                                                                        " cacheVsDesiredDelta=" + Ogre::StringConverter::toString(this->lastProbeResultDistance - desiredDistance));
            }

            if (true == speedExceeded)
            {
                shouldRecast = false;
                targetDistance = desiredDistance;
                this->hasProbedOnce = false;
                recastReason = "speedExceeded";
            }
            else if (true == this->hasProbedOnce)
            {
                const Ogre::Real originDeltaSq = (castOrigin - this->lastProbedOrigin).squaredLength();
                const Ogre::Real targetDeltaSq = (idealPositionVector - this->lastProbedTarget).squaredLength();
                const Ogre::Real epsilonSq = this->probeCacheEpsilon * this->probeCacheEpsilon;

                if (originDeltaSq < epsilonSq && targetDeltaSq < epsilonSq)
                {
                    shouldRecast = false;
                    targetDistance = this->lastProbeResultDistance;
                    recastReason = "cached";
                }
            }

            if (true == this->bShowDebugData)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[ThirdPersonOcclusionCamera] FRAME speed=" + Ogre::StringConverter::toString(cameraSpeed) + " occlusionMaxSpeed=" + Ogre::StringConverter::toString(this->occlusionMaxSpeed) +
                        " speedExceeded=" + Ogre::StringConverter::toString(speedExceeded) + " shouldRecast=" + Ogre::StringConverter::toString(shouldRecast) + " reason=" + recastReason +
                        " desiredDistance=" + Ogre::StringConverter::toString(desiredDistance) + " currentCollisionDistance(before)=" + Ogre::StringConverter::toString(this->currentCollisionDistance));
            }

            Ogre::Real targetDistanceBeforeProbe = targetDistance; // diagnostic: what we'd use if we skipped the probe

            if (true == shouldRecast)
            {
                targetDistance = this->performOcclusionProbe(castOrigin, idealPositionVector, desiredDistance);

                // --- DIAGNOSTIC ONLY: how big was the step this recast just caused?
                if (true == this->bShowDebugData)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ThirdPersonOcclusionCamera] RECASTSTEP oldCachedValue=" + Ogre::StringConverter::toString(this->lastProbeResultDistance) + " newProbedValue=" +
                                                                                            Ogre::StringConverter::toString(targetDistance) + " stepSize=" + Ogre::StringConverter::toString(targetDistance - targetDistanceBeforeProbe));
                }

                this->lastProbedOrigin = castOrigin;
                this->lastProbedTarget = idealPositionVector;
                this->lastProbeResultDistance = targetDistance;
                this->hasProbedOnce = true;
            }

            Ogre::String smoothBranch = "none";

            if (true == this->firstOcclusionSample)
            {
                this->currentCollisionDistance = targetDistance;
                this->firstOcclusionSample = false;
                smoothBranch = "firstSample";
            }
            else if (targetDistance < this->currentCollisionDistance)
            {
                Ogre::Real pullFactor = 1.0f - std::exp(-this->pullInSmoothValue * dt);

                const bool snapRequired = (targetDistance < this->currentCollisionDistance - this->skinMargin * 2.0f);
                if (snapRequired)
                {
                    this->currentCollisionDistance = targetDistance;
                    smoothBranch = "SNAP";
                }
                else
                {
                    this->currentCollisionDistance = this->currentCollisionDistance + (targetDistance - this->currentCollisionDistance) * pullFactor;
                    smoothBranch = "pullIn";
                }
            }
            else
            {
                Ogre::Real releaseFactor = 1.0f - std::exp(-this->releaseSmoothValue * dt);
                this->currentCollisionDistance = this->currentCollisionDistance + (targetDistance - this->currentCollisionDistance) * releaseFactor;
                smoothBranch = "release";
            }

            this->currentCollisionDistance = std::max(this->currentCollisionDistance, this->minDistance);

            blockedClose = (targetDistance <= this->minDistance + 1e-3f) && (desiredDistance > this->minDistance + 1e-3f);

            if (true == this->bShowDebugData)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ThirdPersonOcclusionCamera] SMOOTH targetDistance=" + Ogre::StringConverter::toString(targetDistance) + " branch=" + smoothBranch +
                                                                                        " currentCollisionDistance(after)=" + Ogre::StringConverter::toString(this->currentCollisionDistance));
            }

            finalPositionVector = castOrigin + castDir * this->currentCollisionDistance;

            // --- DIAGNOSTIC ONLY: log the actual world-space camera position every
            // frame so we can see frame-to-frame position jumps directly, in absolute
            // world coordinates - this is what actually determines whether it LOOKS
            // like it flickers, independent of all the distance math above.
            if (true == this->bShowDebugData)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ThirdPersonOcclusionCamera] FINALPOS x=" + Ogre::StringConverter::toString(finalPositionVector.x) + " y=" + Ogre::StringConverter::toString(finalPositionVector.y) +
                                                                                        " z=" + Ogre::StringConverter::toString(finalPositionVector.z));
            }
        }

        // Ground guard: the camera never goes below the player (e.g. a vehicle driving down a steep slope), and if an obstacle
        // closer than minDistance left the camera inside the ground, it is lifted onto the ground surface above it.
        // A negative offset y means the camera is meant to sit BELOW the look at point and look up (e.g. into the sky over the player): then the
        // guard only keeps it 0.5 above the player himself, measured from his position without the look at offset.
        {
            const bool looksUp = this->offsetPosition.y < 0.0f;
            const Ogre::Real minHeight = (true == looksUp) ? 0.5f : std::max(0.5f, this->offsetPosition.y * 0.3f);
            const Ogre::Real height = (finalPositionVector - ((true == looksUp) ? playerBasePosition : playerPosition)).dotProduct(localUp);
            if (height < minHeight)
            {
                finalPositionVector += localUp * (minHeight - height);
            }

            if (true == blockedClose && nullptr != this->ogreNewt)
            {
                const Ogre::Real clearance = this->probeRadius + this->skinMargin;
                const Ogre::Vector3 rayStart = finalPositionVector + localUp * (std::max(1.0f, this->offsetPosition.y) + this->minDistance);
                const Ogre::Vector3 rayEnd = finalPositionVector - localUp * clearance;

                OcclusionRaycast groundRay(this->ogreNewt, rayStart, rayEnd, true, this->physicsBody, this->ignoreGameObjectId, this->ignoreTagName, this->bShowDebugData);
                OgreNewt::BasicRaycast::BasicRaycastInfo groundInfo = groundRay.getFirstHit();
                if (nullptr != groundInfo.getBody() && groundInfo.getDistance() >= 0.0f)
                {
                    const Ogre::Vector3 groundPoint = rayStart + (rayEnd - rayStart) * groundInfo.getDistance();
                    finalPositionVector = groundPoint + localUp * clearance;
                }
            }
        }

        // Pitch limit: when occlusion pulls the camera in (player with the back to a wall,
        // low ceiling), the camera ends up close above the player and looking at the
        // player position made it tilt steeply down onto the head. The look pitch is
        // therefore never steeper than the pitch of the unoccluded ideal position; the
        // look target is raised instead, so the view stays usable (over the shoulder).
        Ogre::Vector3 lookAtTarget = playerPosition;
        {
            const Ogre::Vector3 idealDelta = idealPositionVector - playerPosition;
            const Ogre::Real idealHeight = idealDelta.dotProduct(localUp);
            const Ogre::Real idealHorizontal = (idealDelta - idealHeight * localUp).length();

            const Ogre::Vector3 cameraDelta = finalPositionVector - playerPosition;
            const Ogre::Real cameraHeight = cameraDelta.dotProduct(localUp);
            const Ogre::Vector3 cameraHorizontal = cameraDelta - cameraHeight * localUp;
            const Ogre::Real cameraHorizontalLength = cameraHorizontal.length();

            if (idealHorizontal > 1e-3f && cameraHeight > 0.0f)
            {
                const Ogre::Real maxPitchTangent = std::max(0.0f, idealHeight / idealHorizontal);

                // Steeper than the ideal view (or directly above the player)?
                if (cameraHeight > maxPitchTangent * cameraHorizontalLength)
                {
                    // Horizontal look direction: away from the camera towards the player; blended with the
                    // player forward direction, so it stays continuous when the camera is directly above.
                    Ogre::Vector3 lookForward = -cameraHorizontal + camForward * 0.25f;
                    if (lookForward.squaredLength() < 1e-6f)
                    {
                        lookForward = camForward;
                    }
                    lookForward.normalise();

                    lookAtTarget = finalPositionVector + lookForward - localUp * maxPitchTangent;
                }
            }
        }

        Ogre::Quaternion resultOrientation = MathHelper::getInstance()->computeLookAtQuaternion(finalPositionVector, lookAtTarget, localUp);

        this->camera->setFixedYawAxis(true, localUp);
        NOWA::GraphicsModule::getInstance()->updateCameraOrientation(this->camera, resultOrientation);
        NOWA::GraphicsModule::getInstance()->updateCameraPosition(this->camera, finalPositionVector);
    }

    Ogre::Real ThirdPersonOcclusionCamera::performOcclusionProbe(const Ogre::Vector3& origin, const Ogre::Vector3& target, Ogre::Real desiredDistance)
    {
        if (nullptr == this->ogreNewt || nullptr == this->probeShape)
        {
            return desiredDistance;
        }

        // NOWA::Timer probeTimer;

        Ogre::Real resultDistance = desiredDistance;
        Ogre::String hitName = "none";

        if (true == this->bShowDebugData)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[ThirdPersonOcclusionCamera] ignoreBody ptr=" + Ogre::StringConverter::toString((size_t)this->physicsBody) + " ignoreGameObjectId=" + Ogre::StringConverter::toString(this->ignoreGameObjectId));
        }

        // Sphere sweep against everything EXCEPT the player's own body and Terra - see
        // OcclusionConvexcast above for why Terra is excluded (a crash inside Newton's
        // own continuous-collision code, not a bug in this calling code).
        OcclusionConvexcast convex(this->ogreNewt, this->probeShape, origin, Ogre::Quaternion::IDENTITY, target, 1, 0, this->physicsBody, this->ignoreGameObjectId, this->ignoreTagName, this->bShowDebugData);

        if (convex.getContactsCount() > 0)
        {
            OgreNewt::BasicConvexcast::ConvexcastContactInfo info = convex.getInfoAt(0);

            // Normalized [0,1] sweep parameter - see header comment.
            Ogre::Real t = convex.getDistanceToFirstHit();
            if (t >= 0.0f)
            {
                Ogre::Real hitDistance = t * desiredDistance;
                //  Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ThirdPersonOcclusionCamera] RAW hitDistance=" + Ogre::StringConverter::toString(hitDistance) + " t=" + Ogre::StringConverter::toString(t));
                Ogre::Real candidate = std::max(this->minDistance, hitDistance - this->skinMargin);
                if (candidate < resultDistance)
                {
                    resultDistance = candidate;
                    if (nullptr != info.mBody && nullptr != info.mBody->getOgreNode())
                    {
                        hitName = info.mBody->getOgreNode()->getName();
                    }
                }
            }
        }

        // Terra (and TreeCollision) cluster: a SMALL CLUSTER of parallel rays, not a
        // single ray. probeRadius does NOT help Terra at all otherwise - it only
        // sizes the convex sweep's sphere above, and Terra is deliberately excluded
        // from that sweep entirely (the crash workaround). A single ray reports
        // "clear" along one infinitely-thin line; on sloped ground the actual
        // terrain surface, which has width, can still intrude into the camera's real
        // physical footprint at a point the one ray never sampled - matching exactly
        // "camera sees partly the world, partly beyond it" on a Terra hill. Reusing
        // probeRadius here gives Terra the same footprint size the sweep already
        // gives everything else, via the cheapest mechanism that doesn't touch the
        // crashing continuous-collision code path.
        Ogre::Vector3 castDir = (target - origin);
        Ogre::Real castLen = castDir.length();
        if (castLen > 1e-4f)
        {
            castDir /= castLen;

            Ogre::Vector3 up = Ogre::Vector3::UNIT_Y;
            if (Ogre::Math::Abs(castDir.dotProduct(up)) > 0.95f)
            {
                up = Ogre::Vector3::UNIT_X;
            }
            Ogre::Vector3 right = castDir.crossProduct(up).normalisedCopy();
            Ogre::Vector3 trueUp = right.crossProduct(castDir).normalisedCopy();

            Ogre::Vector3 offsets[5] = {Ogre::Vector3::ZERO, right * this->probeRadius, -right * this->probeRadius, trueUp * this->probeRadius, -trueUp * this->probeRadius};

            for (int i = 0; i < 5; ++i)
            {
                OcclusionRaycast ray(this->ogreNewt, origin + offsets[i], target + offsets[i], true, this->physicsBody, this->ignoreGameObjectId, this->ignoreTagName, this->bShowDebugData);
                OgreNewt::BasicRaycast::BasicRaycastInfo rayInfo = ray.getFirstHit();

                if (nullptr != rayInfo.getBody())
                {
                    // Same normalized [0,1] convention as the sweep - see
                    // BasicRaycast::go()'s "normalized t" comment.
                    Ogre::Real t = rayInfo.getDistance();
                    if (t >= 0.0f)
                    {
                        Ogre::Real hitDistance = t * desiredDistance;
                        Ogre::Real candidate = std::max(this->minDistance, hitDistance - this->skinMargin);
                        if (candidate < resultDistance)
                        {
                            resultDistance = candidate;
                            hitName = (nullptr != rayInfo.getBody()->getOgreNode()) ? rayInfo.getBody()->getOgreNode()->getName() : "?";
                        }
                    }
                }
            }
        }

        /*if (true == this->bShowDebugData)
        {
            unsigned long elapsedMicroseconds = probeTimer.getMicroseconds();

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ThirdPersonOcclusionCamera] PROBE origin=" + Ogre::StringConverter::toString(origin) + " target=" + Ogre::StringConverter::toString(target) +
                                                                                    " desiredDistance=" + Ogre::StringConverter::toString(desiredDistance) + " probeRadius=" + Ogre::StringConverter::toString(this->probeRadius) +
                                                                                    " elapsedMicroseconds=" + Ogre::StringConverter::toString((unsigned int)elapsedMicroseconds) + " hitBody='" + hitName + "'" +
                                                                                    " resultDistance=" + Ogre::StringConverter::toString(resultDistance));
        }*/

        return resultDistance;
    }

    void ThirdPersonOcclusionCamera::rotateCamera(Ogre::Real dt, bool forJoyStick)
    {
    }

    Ogre::Vector3 ThirdPersonOcclusionCamera::getPosition(void)
    {
        return this->camera->getPosition();
    }

    Ogre::Quaternion ThirdPersonOcclusionCamera::getOrientation(void)
    {
        return this->camera->getOrientation();
    }

}; // namespace end