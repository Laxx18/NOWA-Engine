#include "NOWAPrecompiled.h"
#include "TranslationModule.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/MyGUIComponents.h"
#include "main/Core.h"

#include <fstream>
#include <sstream>

#include <windows.h>

namespace
{
    const Ogre::String DEFAULT_LANGUAGE = "English";

    Ogre::String trim(const Ogre::String& text)
    {
        const size_t start = text.find_first_not_of(" \t\r\n");
        if (Ogre::String::npos == start)
        {
            return Ogre::String();
        }
        const size_t end = text.find_last_not_of(" \t\r\n");
        return text.substr(start, end - start + 1);
    }

    // "\n" written in the translation file is a line break, like in the captions of the scenes
    Ogre::String unescape(const Ogre::String& text)
    {
        Ogre::String result;
        result.reserve(text.size());
        for (size_t i = 0; i < text.size(); ++i)
        {
            if ('\\' == text[i] && i + 1 < text.size() && 'n' == text[i + 1])
            {
                result += '\n';
                ++i;
                continue;
            }
            result += text[i];
        }
        return result;
    }

    // "EN:", "DE:", "FR:" ... at the start of a line. Returns the prefix without colon, empty if the line has none.
    Ogre::String getLinePrefix(const Ogre::String& line, Ogre::String& rest)
    {
        const size_t colon = line.find(':');
        if (colon < 2 || colon > 3)
        {
            return Ogre::String();
        }
        for (size_t i = 0; i < colon; ++i)
        {
            if (line[i] < 'A' || line[i] > 'Z')
            {
                return Ogre::String();
            }
        }
        rest = trim(line.substr(colon + 1));
        return line.substr(0, colon);
    }
}

namespace NOWA
{
    TranslationModule::TranslationModule() : language(DEFAULT_LANGUAGE), settingsLoaded(false), translationsLoaded(false), languageVersion(0)
    {
    }

    TranslationModule::~TranslationModule()
    {
    }

    TranslationModule* TranslationModule::getInstance()
    {
        static TranslationModule instance;

        return &instance;
    }

    Ogre::String TranslationModule::translate(const Ogre::String& text)
    {
        if (true == text.empty())
        {
            return text;
        }

        std::lock_guard<std::mutex> lock(this->mutex);

        this->ensureLoaded();

        if (DEFAULT_LANGUAGE == this->language || true == this->translations.empty())
        {
            return text;
        }

        auto it = this->translations.find(text);
        if (it != this->translations.end())
        {
            return it->second;
        }

        // Leading or trailing blanks in a caption should not make the translation fail
        const Ogre::String trimmedText = trim(text);
        if (true == trimmedText.empty())
        {
            return text;
        }

        it = this->translations.find(trimmedText);
        if (it != this->translations.end())
        {
            return it->second;
        }

        // Numbers, single characters etc. need no translation
        bool hasLetters = false;
        for (const char c : trimmedText)
        {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
            {
                hasLetters = true;
                break;
            }
        }

        // A text with digits is put together at runtime, e.g. "Zeit: 0:08:59" (tr("Time:") .. " " .. time in Lua, the HUD sets it every second).
        // Its parts are translated already, and as each value is a new text, it flooded the log with a "missing" line per second.
        bool hasDigits = false;
        for (const char c : trimmedText)
        {
            if (c >= '0' && c <= '9')
            {
                hasDigits = true;
                break;
            }
        }

        if (true == hasLetters && false == hasDigits && this->loggedMissingTexts.find(trimmedText) == this->loggedMissingTexts.end())
        {
            this->loggedMissingTexts.insert(trimmedText);
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[TranslationModule] Missing " + this->language + " translation for: 'EN: " + trimmedText + "'");
        }

        return text;
    }

    void TranslationModule::setLanguage(const Ogre::String& language)
    {
        std::lock_guard<std::mutex> lock(this->mutex);

        this->language = true == language.empty() ? DEFAULT_LANGUAGE : language;
        this->settingsLoaded = true;
        this->translationsLoaded = false;
        this->translations.clear();
        this->loggedMissingTexts.clear();

        this->saveSettings();

        this->languageVersion++;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[TranslationModule] Language set to: " + this->language);
    }

    Ogre::String TranslationModule::getLanguage(void)
    {
        std::lock_guard<std::mutex> lock(this->mutex);

        if (false == this->settingsLoaded)
        {
            this->loadSettings();
        }
        return this->language;
    }

    Ogre::String TranslationModule::getSystemLanguage(void) const
    {
        const LANGID languageId = GetUserDefaultUILanguage();
        if (LANG_GERMAN == PRIMARYLANGID(languageId))
        {
            return "German";
        }
        return DEFAULT_LANGUAGE;
    }

    Ogre::String TranslationModule::toLatin1(const Ogre::String& utf8Text) const
    {
        Ogre::String result;
        result.reserve(utf8Text.size());

        const size_t size = utf8Text.size();
        size_t i = 0;
        while (i < size)
        {
            const unsigned char c = static_cast<unsigned char>(utf8Text[i]);

            if (c < 0x80)
            {
                result += static_cast<char>(c);
                ++i;
                continue;
            }

            unsigned int codePoint = 0;
            size_t length = 0;
            if (0xC0 == (c & 0xE0))
            {
                codePoint = c & 0x1F;
                length = 2;
            }
            else if (0xE0 == (c & 0xF0))
            {
                codePoint = c & 0x0F;
                length = 3;
            }
            else if (0xF0 == (c & 0xF8))
            {
                codePoint = c & 0x07;
                length = 4;
            }
            else
            {
                // Not UTF-8 (already Latin-1 or broken): taken as it is
                result += static_cast<char>(c);
                ++i;
                continue;
            }

            bool valid = i + length <= size;
            for (size_t k = 1; true == valid && k < length; ++k)
            {
                const unsigned char next = static_cast<unsigned char>(utf8Text[i + k]);
                if (0x80 != (next & 0xC0))
                {
                    valid = false;
                    break;
                }
                codePoint = (codePoint << 6) | (next & 0x3F);
            }

            if (false == valid)
            {
                result += static_cast<char>(c);
                ++i;
                continue;
            }

            i += length;

            if (codePoint >= 0xA0 && codePoint <= 0xFF)
            {
                result += static_cast<char>(static_cast<unsigned char>(codePoint));
            }
            else if (0x2018 == codePoint || 0x2019 == codePoint || 0x201A == codePoint)
            {
                result += '\'';
            }
            else if (0x201C == codePoint || 0x201D == codePoint || 0x201E == codePoint)
            {
                result += '"';
            }
            else if (0x2013 == codePoint || 0x2014 == codePoint)
            {
                result += '-';
            }
            else if (0x2026 == codePoint)
            {
                result += "...";
            }
            else
            {
                result += '?';
            }
        }
        return result;
    }

    void TranslationModule::reload(void)
    {
        std::lock_guard<std::mutex> lock(this->mutex);

        this->translationsLoaded = false;
        this->translations.clear();
        this->loggedMissingTexts.clear();
    }

    void TranslationModule::refreshTextsIfLanguageChanged(GameObjectController* gameObjectController)
    {
        if (nullptr == gameObjectController)
        {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(this->mutex);

            unsigned int shownVersion = 0;
            auto it = this->refreshedVersions.find(gameObjectController);
            if (it != this->refreshedVersions.end())
            {
                shownVersion = it->second;
            }

            if (shownVersion == this->languageVersion)
            {
                return;
            }
            this->refreshedVersions[gameObjectController] = this->languageVersion;
        }

        // Outside of the lock: setCaption translates again. The caption attributes are English, so setting them again shows the new language.
        for (const auto& textCompPtr : gameObjectController->getGameObjectComponents<MyGUITextComponent>())
        {
            textCompPtr->setCaption(textCompPtr->getCaption());
        }
        for (const auto& buttonCompPtr : gameObjectController->getGameObjectComponents<MyGUIButtonComponent>())
        {
            buttonCompPtr->setCaption(buttonCompPtr->getCaption());
        }
        for (const auto& checkBoxCompPtr : gameObjectController->getGameObjectComponents<MyGUICheckBoxComponent>())
        {
            checkBoxCompPtr->setCaption(checkBoxCompPtr->getCaption());
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[TranslationModule] Texts shown again in: " + this->language);
    }

    void TranslationModule::ensureLoaded(void)
    {
        if (false == this->settingsLoaded)
        {
            this->loadSettings();
        }

        // Another project (NOWA-Design) or the first scene is loaded now
        if (true == this->translationsLoaded && this->loadedProjectPath != Core::getSingletonPtr()->getCurrentProjectPath())
        {
            this->translationsLoaded = false;
            this->translations.clear();
            this->loggedMissingTexts.clear();
        }

        if (false == this->translationsLoaded)
        {
            this->loadTranslations();
        }
    }

    void TranslationModule::loadSettings(void)
    {
        // The project name is needed for the save folder, it is known as soon as the first scene is loaded. Until then the Windows language
        // is used and the settings are read again with the next text.
        if (true == Core::getSingletonPtr()->getProjectName().empty())
        {
            this->language = this->getSystemLanguage();
            return;
        }

        const Ogre::String settingsFilePathName = Core::getSingletonPtr()->getSaveFilePathName("LanguageSettings", ".cfg");
        if (true == settingsFilePathName.empty())
        {
            this->language = this->getSystemLanguage();
            return;
        }

        this->settingsLoaded = true;

        std::ifstream inFile(settingsFilePathName);
        if (false == inFile.good())
        {
            // First start: the language of Windows decides
            this->language = this->getSystemLanguage();
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[TranslationModule] No language chosen yet, taking the Windows language: " + this->language);
            return;
        }

        Ogre::String line;
        while (std::getline(inFile, line))
        {
            line = trim(line);
            const size_t equals = line.find('=');
            if (Ogre::String::npos != equals && "Language" == trim(line.substr(0, equals)))
            {
                const Ogre::String value = trim(line.substr(equals + 1));
                if (false == value.empty())
                {
                    this->language = value;
                }
            }
        }
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[TranslationModule] Language: " + this->language);
    }

    void TranslationModule::saveSettings(void)
    {
        if (true == Core::getSingletonPtr()->getProjectName().empty())
        {
            return;
        }

        const Ogre::String settingsFilePathName = Core::getSingletonPtr()->getSaveFilePathName("LanguageSettings", ".cfg");
        if (true == settingsFilePathName.empty())
        {
            return;
        }

        std::ofstream outFile(settingsFilePathName, std::ios::out | std::ios::trunc);
        if (false == outFile.good())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[TranslationModule] Could not save the language to: " + settingsFilePathName);
            return;
        }
        outFile << "Language=" << this->language << "\n";
    }

    void TranslationModule::loadTranslations(void)
    {
        this->translations.clear();

        const Ogre::String projectPath = Core::getSingletonPtr()->getCurrentProjectPath();
        // No scene loaded yet: tried again with the next text
        if (true == projectPath.empty())
        {
            return;
        }

        this->translationsLoaded = true;
        this->loadedProjectPath = projectPath;

        if (DEFAULT_LANGUAGE == this->language)
        {
            return;
        }

        const Ogre::String filePathName = projectPath + "/Translations/" + this->language + ".txt";
        std::ifstream inFile(filePathName, std::ios::in | std::ios::binary);
        if (false == inFile.good())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[TranslationModule] No translation file: " + filePathName + ", texts stay English.");
            return;
        }

        std::stringstream buffer;
        buffer << inFile.rdbuf();
        Ogre::String content = buffer.str();

        // UTF-8 BOM
        if (content.size() >= 3 && '\xEF' == content[0] && '\xBB' == content[1] && '\xBF' == content[2])
        {
            content.erase(0, 3);
        }

        std::istringstream lines(content);
        Ogre::String line;
        Ogre::String englishText;
        bool hasEnglishText = false;
        unsigned int lineNumber = 0;

        while (std::getline(lines, line))
        {
            ++lineNumber;
            line = trim(line);
            if (true == line.empty() || '#' == line[0])
            {
                continue;
            }

            Ogre::String rest;
            const Ogre::String prefix = getLinePrefix(line, rest);
            if (true == prefix.empty())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[TranslationModule] " + filePathName + " line " + Ogre::StringConverter::toString(lineNumber) + ": no 'EN:' or 'DE:' at the start, line skipped.");
                continue;
            }

            if ("EN" == prefix)
            {
                englishText = unescape(rest);
                hasEnglishText = true;
            }
            else if (true == hasEnglishText)
            {
                if (false == rest.empty())
                {
                    this->translations[englishText] = unescape(rest);
                }
                hasEnglishText = false;
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[TranslationModule] Loaded " + Ogre::StringConverter::toString(this->translations.size()) + " " + this->language + " translations from: " + filePathName);
    }

}; // namespace end
