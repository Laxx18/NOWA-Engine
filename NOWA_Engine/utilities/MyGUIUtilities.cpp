#include "NOWAPrecompiled.h"
#include "MyGUIUtilities.h"

namespace NOWA
{
	MyGUIUtilities* MyGUIUtilities::getInstance()
	{
		static MyGUIUtilities instance;
		return &instance;
	}

	MyGUI::IntPoint MyGUIUtilities::getScaledTextOffset(const Ogre::Vector2& textOffset) const
    {
        const float referenceScreenWidth = 2560.0f;
        const float referenceScreenHeight = 1080.0f;
        const MyGUI::IntSize viewSize = MyGUI::RenderManager::getInstance().getViewSize();
        if (viewSize.width <= 0 || viewSize.height <= 0)
        {
            return MyGUI::IntPoint(static_cast<int>(textOffset.x), static_cast<int>(textOffset.y));
        }

        const float scaledX = textOffset.x * (static_cast<float>(viewSize.width) / referenceScreenWidth);
        const float scaledY = textOffset.y * (static_cast<float>(viewSize.height) / referenceScreenHeight);

        return MyGUI::IntPoint(static_cast<int>(scaledX >= 0.0f ? scaledX + 0.5f : scaledX - 0.5f), static_cast<int>(scaledY >= 0.0f ? scaledY + 0.5f : scaledY - 0.5f));
    }

}; // namespace end