#ifndef RENDER_QUEUE_ENUMS_H
#define RENDER_QUEUE_ENUMS_H

namespace NOWA
{
    /*
    RenderQueue ID range [0; 100) & [200; 225) default to FAST (i.e. for v2 objects, like Items)
    RenderQueue ID range [100; 200) & [225; 256) default to V1_FAST (i.e. for v1 objects, like v1::Entity)
    By default new Items and other v2 objects are placed in RenderQueue ID 10
    By default new v1::Entity and other v1 objects are placed in RenderQueue ID 110
    */
    enum eRenderQueues
    {
        RENDER_QUEUE_EARLY_FIRST = 0,
        RENDER_QUEUE_V2_MESH = 10,    // E.g. Ogre::ManualObject, Item
        RENDER_QUEUE_TERRA = 11,      // Terra v2
        RENDER_QUEUE_DISTORTION = 16, // fast
        RENDER_QUEUE_PARTICLE_STUFF = 155,
        RENDER_QUEUE_LEGACY = 156,
        RENDER_QUEUE_V2_MANUAL = 212,
        RENDER_QUEUE_V2_TRANSPARENT = 213,
        RENDER_QUEUE_PARTICLE_TRANSPARENT = 214,
        RENDER_QUEUE_V2_OBJECTS_ALWAYS_IN_FOREGROUND = 220, // E.g. Ogre::ManualObject, Item
        // Objects that must be drawn on top of everything and must not be touched by any post effect (water volume, custom volume,
        // distortion, SSAO, HDR), e.g. a speech bubble with 'Always Present'. NOT rendered by the main scene passes, but by an own
        // scene pass in the final composition node, after all post effects and before MyGUI (see WorkspaceBaseComponent::createFinalRenderNode).
        // Objects there must not depth test. Order inside the queue via Renderable::setRenderQueueSubGroup.
        // Attention: NOT 253. 253 is MyGUI's own queue (Ogre2RenderManager::RENDER_QUEUE_OVERLAY, DisableSort). Sorting it (AppState)
        // shuffled the draw order of the widgets: texts, buttons and inventory icons ended up behind the HUD window.
        RENDER_QUEUE_ALWAYS_PRESENT = 251,
        RENDER_QUEUE_GIZMO = 252,
        RENDER_QUEUE_MAX = 254 // MyGUI
    };

}; // namespace end

#endif // RENDER_QUEUE_ENUMS_H