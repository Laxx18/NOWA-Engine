#ifndef TRANSLATION_MODULE_H
#define TRANSLATION_MODULE_H

#include "defines.h"

#include <map>
#include <mutex>
#include <set>
#include <unordered_map>

namespace NOWA
{
    class GameObjectController;

    /**
     * @brief	Translates texts of a game into the language chosen by the player.
     *			The key of a translation is the English text itself, exactly as it stands in the scene or in Lua. So nothing in the scenes has to be
     *			changed: the SpeechBubbleComponent and the MyGUI components translate when they show a text, Lua uses tr("...") for texts it builds itself.
     *			The translations of a language are in "<ProjectFolder>/Translations/<Language>.txt" (UTF-8), e.g. "Translations/German.txt":
     *
     *				# Comment
     *				EN: Mirror, mirror on the wall ...
     *				DE: Spiegel, Spiegel an der Wand ...
     *
     *			A line starting with "EN:" is the English text, the next line with any other "XX:" prefix its translation. "\n" in a text is a line break.
     *			A text without translation stays English and is logged once, so missing translations show up in the log.
     *			The chosen language is saved in the save folder of the game (LanguageSettings.cfg). Without that file (first start) the Windows user language
     *			decides: German, if Windows is German, else English.
     *			Thread safe: texts are translated on the logic thread (Lua) and on the render thread (components).
     */
    class EXPORTED TranslationModule
    {
    public:
        static TranslationModule* getInstance();

        /**
         * @brief	Translates the English text into the current language. Returns the text unchanged, if the language is English or there is no translation.
         */
        Ogre::String translate(const Ogre::String& text);

        /**
         * @brief	Sets and saves the language, e.g. "English" or "German". The translations are loaded again.
         */
        void setLanguage(const Ogre::String& language);

        /**
         * @brief	Gets the current language. On the first call the saved language is read, or the Windows user language is taken.
         */
        Ogre::String getLanguage(void);

        /**
         * @brief	Gets the language of Windows for the user: "German" or "English" (every other language).
         */
        Ogre::String getSystemLanguage(void) const;

        Ogre::String getVoiceFileName(const Ogre::String& englishCaption);

        /**
         * @brief	Converts an UTF-8 text into single byte Latin-1 (ISO 8859-1), for Ogre fonts, which look up one glyph per char.
         *			Umlauts and the sharp s are in Latin-1. Typographic quotes, dashes and the ellipsis are replaced by their ASCII forms, other
         *			characters by '?'. Ogre fonts must have 'code_points 33-255' in their fontdef, else the glyphs above 166 are missing.
         */
        Ogre::String toLatin1(const Ogre::String& utf8Text) const;

        /**
         * @brief	Forgets the loaded translations, they are read again with the next translate. E.g. after the translation file was edited.
         */
        void reload(void);

        /**
         * @brief	Shows the MyGUI texts (text, button, check box components) of the given game object controller again in the current language,
         *			if the language was changed since the last time. Called by AppState::resume, so the menu and the game below the configuration
         *			show the new language at once. Texts set by Lua are set again by the scripts themselves.
         */
        void refreshTextsIfLanguageChanged(GameObjectController* gameObjectController);

    private:
        TranslationModule();
        ~TranslationModule();

        void ensureLoaded(void);
        void loadSettings(void);
        void saveSettings(void);
        void loadTranslations(void);

    private:
        std::mutex mutex;
        Ogre::String language;
        bool settingsLoaded;
        bool translationsLoaded;
        Ogre::String loadedProjectPath;
        std::unordered_map<Ogre::String, Ogre::String> translations;
        std::set<Ogre::String> loggedMissingTexts;
        // Increased with each language change. A controller not in the map counts as version 0 (texts shown before any change).
        unsigned int languageVersion;
        std::map<GameObjectController*, unsigned int> refreshedVersions;
    };

}; //namespace end

#endif
