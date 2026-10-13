#include "OgreNewt_Stdafx.h"
#include "OgreNewt_PlayerController.h"

namespace OgreNewt
{
    OgreNewtPlayerController::OgreNewtPlayerController(Owner* owner, const ndMatrix& localAxis, ndFloat32 mass, ndFloat32 radius, ndFloat32 height, ndFloat32 stepHeight) :
        ndBodyPlayerCapsule(localAxis, mass, radius, height, stepHeight),
        m_owner(owner)
    {
    }

    void OgreNewtPlayerController::ApplyInputs(ndFloat32 timestep)
    {
        if (!m_owner)
        {
            return;
        }

        // Respect activation state from the body
        if (!m_owner->isActive())
        {
            SetForwardSpeed(0.0f);
            SetLateralSpeed(0.0f);
            return;
        }

        // ND4 removed ndBodyPlayerCapsule::m_mass. The name now resolves to ndBodyKinematic::m_mass,
        // which is an ndVector (inertia in x, y, z and the mass in w), so the scalar mass is read
        // through GetMassMatrix().m_w - exactly what ndBodyPlayerCapsule itself does internally.
        const ndFloat32 mass = GetMassMatrix().m_w;

        // Gravity (direction may be changed via setGravityDirection)
        const Ogre::Vector3 g = m_owner->getGravity();
        const ndVector gravity(g.x, g.y, g.z, ndFloat32(0.0f));
        m_impulse += gravity.Scale(mass * timestep);

        // jump (one-shot)
        if (m_owner->consumeJumpFlag() && IsOnFloor())
        {
            m_impulse += ndVector(0.0f, ndFloat32(m_owner->getJumpSpeed() * mass), 0.0f, 0.0f);
        }

        // map desired movement
        ndFloat32 fwd = 0.0f;
        ndFloat32 str = 0.0f;

        if (m_owner->forwardCmd() > 0.0f)
        {
            fwd = ndFloat32(m_owner->getWalkSpeed());
        }
        else if (m_owner->forwardCmd() < 0.0f)
        {
            fwd = -ndFloat32(m_owner->getWalkSpeed());
        }

        if (m_owner->strafeCmd() > 0.0f)
        {
            str = ndFloat32(m_owner->getWalkSpeed());
        }
        else if (m_owner->strafeCmd() < 0.0f)
        {
            str = -ndFloat32(m_owner->getWalkSpeed());
        }

        // normalize diagonal speed to walkSpeed
        if (fwd && str)
        {
            const ndFloat32 mag = ndSqrt(fwd * fwd + str * str);
            const ndFloat32 invMag = ndFloat32(m_owner->getWalkSpeed()) / mag;
            fwd *= invMag;
            str *= invMag;
        }

        SetForwardSpeed(fwd);
        SetLateralSpeed(str);
        SetHeadingAngle(ndFloat32(m_owner->headingCmd().valueRadians()));
    }

    ndFloat32 OgreNewtPlayerController::ContactFrictionCallback(const ndVector& position, const ndVector& normal, ndInt32 contactId, const ndBodyKinematic* const otherBody) const
    {
        PlayerCallback* cb = (m_owner ? m_owner->getCallback() : nullptr);
        if (!cb)
        {
            return ndFloat32(2.0f);
        }

        const Ogre::Vector3 pos(position.m_x, position.m_y, position.m_z);
        const Ogre::Vector3 nrm(normal.m_x, normal.m_y, normal.m_z);

        // If you want the other OgreNewt::Body here, you'd need a mapping from ndBodyKinematic to OgreNewt::Body.
        // We return nullptr safely for now or wire it via BodyNotify if you keep that on all dynamic bodies.
        const OgreNewt::Body* other = nullptr;
        return ndFloat32(cb->onContactFriction(nullptr, pos, nrm, contactId, other));
    }

} // end NAMESPACE OgreNewt
