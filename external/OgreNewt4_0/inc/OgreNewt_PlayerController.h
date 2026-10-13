/*
OgreNewt Library

Ogre implementation of Newton Game Dynamics SDK

OgreNewt basically has no license, you may use any or all of the library however you desire... I hope it can help you in any way.

by melven

*/
#ifndef _INCLUDE_OGRENEWT_PLAYERCONTROLLER
#define _INCLUDE_OGRENEWT_PLAYERCONTROLLER

#include "OgreNewt_Body.h"
#include "OgreNewt_Prerequisites.h"
#include "OgreNewt_World.h"

#include <OgreQuaternion.h>
#include <OgreVector3.h>

// ND4
#include "ndBodyPlayerCapsule.h"
#include "ndSharedPtr.h"
#include "ndWorld.h"

namespace OgreNewt
{
    class PlayerControllerBody;

    class _OgreNewtExport PlayerCallback{public : PlayerCallback(){} virtual ~PlayerCallback(){}

        // Return friction scale (like before). 2.0f ~ high friction.
        virtual Ogre::Real onContactFriction(const OgreNewt::PlayerControllerBody* visitor, const Ogre::Vector3& position, const Ogre::Vector3& normal, int contactId, const OgreNewt::Body* other){return 2.0f;
}

// Optional contact notification
virtual void onContact(const OgreNewt::PlayerControllerBody* visitor, const Ogre::Vector3& position, const Ogre::Vector3& normal, Ogre::Real penetration, int contactId, const OgreNewt::Body* other)
{
}
}
;

// Implementation lives in OgreNewt_PlayerController.cpp, so changes to the controller logic only
// rebuild OgreNewt and not every module that includes OgreNewt.h.
class OgreNewtPlayerController : public ndBodyPlayerCapsule
{
public:
    class Owner
    {
    public:
        virtual ~Owner() = default;
        virtual Ogre::Vector3 getGravity() const = 0;
        virtual Ogre::Real getWalkSpeed() const = 0;
        virtual Ogre::Real getJumpSpeed() const = 0;
        virtual bool consumeJumpFlag() = 0; // returns true once when jump requested
        virtual Ogre::Real forwardCmd() const = 0;
        virtual Ogre::Real strafeCmd() const = 0;
        virtual Ogre::Radian headingCmd() const = 0;
        virtual bool isActive() const = 0;
        virtual PlayerCallback* getCallback() const = 0;
    };

    OgreNewtPlayerController(Owner* owner, const ndMatrix& localAxis, ndFloat32 mass, ndFloat32 radius, ndFloat32 height, ndFloat32 stepHeight);

    // Called by ND4 each physics step
    void ApplyInputs(ndFloat32 timestep) override;

    // Friction hook (like your old onContactFriction). Called per contact.
    ndFloat32 ContactFrictionCallback(const ndVector& position, const ndVector& normal, ndInt32 contactId, const ndBodyKinematic* const otherBody) const override;

private:
    Owner* m_owner; // not owned
};

} // end NAMESPACE OgreNewt

#endif // _INCLUDE_OGRENEWT_PLAYERCONTROLLER
