#ifndef MYGUI_UTILITIES_H
#define MYGUI_UTILITIES_H

#include "defines.h"

#include "MyGUI.h"

namespace NOWA
{

	class EXPORTED MyGUIUtilities
	{
	public:
		/**
		* @brief		Sets the font size for the given widget.
		* @param[in]	textBox			The textBox to set the font size for
		* @param[in]	fontSize		The font size to set. Minimum value is 10 and maximum value is 60. Odd font sizes will be rounded to the next even font size. E.g. 23 will become 24.
		* return		actualFontSize	Returns the actual font size, that has maybe been adapted due to border constraints or odd to even rounding.
		* @note			Internally the correct font name is chosen, that matches the font size in order to prevent aliasing rendering artifacts.
		*/
        template <class T> unsigned int setFontSize(T* textBox, unsigned int fontSize)
        {
            if (nullptr == textBox)
            {
                return fontSize;
            }

            // Allow only even numbers like 20, 22, hence 23 e.g. will become 24
            if (fontSize % 2 != 0)
            {
                fontSize += 1;
            }
            if (fontSize > 60)
            {
                fontSize = 60;
            }
            else if (fontSize < 10)
            {
                fontSize = 10;
            }

            // Positions and sizes of the widgets are relative to the screen, the font height is in pixels. So the font is scaled with the screen size,
            // relative to the resolution the layouts have been designed for (2560 x 1080). Width and height are both checked and the smaller factor wins,
            // because at 1920 x 1080 only the width shrinks (widgets get narrower) and at 1280 x 800 (Steam Deck) both do.
            // Only the chosen font is scaled, the returned (designer) font size stays as it is, so that it is not written back scaled into the attribute.
            const float referenceScreenWidth = 2560.0f;
            const float referenceScreenHeight = 1080.0f;
            unsigned int scaledFontSize = fontSize;
            const MyGUI::IntSize viewSize = MyGUI::RenderManager::getInstance().getViewSize();
            if (viewSize.width > 0 && viewSize.height > 0)
            {
                const float scale = std::min(static_cast<float>(viewSize.width) / referenceScreenWidth, static_cast<float>(viewSize.height) / referenceScreenHeight);
                scaledFontSize = static_cast<unsigned int>(static_cast<float>(fontSize) * scale + 0.5f);
                if (scaledFontSize % 2 != 0)
                {
                    scaledFontSize += 1;
                }
                if (scaledFontSize > 60)
                {
                    scaledFontSize = 60;
                }
                else if (scaledFontSize < 10)
                {
                    scaledFontSize = 10;
                }
            }

            Ogre::String fontName = "NOWA_" + Ogre::StringConverter::toString(scaledFontSize) + "_Font";
            // Choses the correct font
            textBox->setFontName(fontName);
            // Does mess up with rendering: because the font is already used as font size, and additionally adding font size to font size is terrible.
            // textBox->setFontHeight(fontSize);

            return fontSize;
        }

        /**
         * @brief		Scales a designer text offset (in pixels) from the reference resolution the layouts have been designed for (2560 x 1080) to the current view size.
         * @param[in]	textOffset		The text offset in pixels at the reference resolution, as stored in the scene.
         * return		scaledOffset	The text offset in pixels for the current view size.
         * @note			Position and size of the widgets are relative to the screen, but the text offset is in pixels. Without scaling, an offset of 500 pixels
         *				shifts the text of a 1024 pixel wide button at 1280 x 800 (Steam Deck) out of the button. X is scaled with the width and y with the height,
         *				because the widget itself is scaled per axis too.
         */
        MyGUI::IntPoint getScaledTextOffset(const Ogre::Vector2& textOffset) const;
	public:
		static MyGUIUtilities* getInstance();
	};

}; // namespace end


#endif