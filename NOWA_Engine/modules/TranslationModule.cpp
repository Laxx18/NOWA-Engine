#include "NOWAPrecompiled.h"
#include "TranslationModule.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/MyGUIComponents.h"
#include "main/Core.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>

#include <windows.h>

namespace
{
    const Ogre::String DEFAULT_LANGUAGE = "English";

    // File type of the voice files. OgreAL plays ".ogg" as well as ".wav".
    const Ogre::String VOICE_FILE_EXTENSION = ".ogg";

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

    // ---- voice helpers begin ----

    // "# == Lax" / "# == NoTTS" at the start of a line: returns the name, empty if the line is no speaker marker.
    // "# ===== Intro =====" is a section header, not a marker.
    Ogre::String getSpeakerMarker(const Ogre::String& line)
    {
        if (true == line.empty() || '#' != line[0])
        {
            return Ogre::String();
        }

        size_t pos = 1;
        while (pos < line.size() && (' ' == line[pos] || '\t' == line[pos]))
        {
            ++pos;
        }

        if (pos + 2 >= line.size() || '=' != line[pos] || '=' != line[pos + 1] || (' ' != line[pos + 2] && '\t' != line[pos + 2]))
        {
            return Ogre::String();
        }
        return trim(line.substr(pos + 2));
    }

    // "# ===== Intro (Prehistory.scene) =====": three or more '=' behind the '#'
    bool isSectionHeader(const Ogre::String& line)
    {
        if (true == line.empty() || '#' != line[0])
        {
            return false;
        }

        size_t pos = 1;
        while (pos < line.size() && (' ' == line[pos] || '\t' == line[pos]))
        {
            ++pos;
        }

        size_t equalsCount = 0;
        while (pos < line.size() && '=' == line[pos])
        {
            ++equalsCount;
            ++pos;
        }
        return equalsCount >= 3;
    }

    // "# == NoTTS": everything below is no spoken text (menus, HUD, credits ...)
    bool isNoTtsSpeaker(const Ogre::String& speaker)
    {
        Ogre::String lower = speaker;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return "notts" == lower;
    }

    // Removes the [audio tags]: "[playful] Hello [laughs] there" -> "Hello there".
    Ogre::String stripAudioTags(const Ogre::String& text)
    {
        Ogre::String result;
        result.reserve(text.size());

        const size_t size = text.size();
        size_t i = 0;
        while (i < size)
        {
            if ('[' == text[i])
            {
                const size_t close = text.find(']', i + 1);
                if (Ogre::String::npos != close)
                {
                    i = close + 1;

                    const bool lastIsSpace = false == result.empty() && ' ' == result.back();
                    const bool lastIsOpening = false == result.empty() && ('\'' == result.back() || '"' == result.back() || '(' == result.back());
                    if (i < size && Ogre::String::npos != Ogre::String(".,!?;:'\"").find(text[i]) && true == lastIsSpace)
                    {
                        // "Hello [sighs]." -> "Hello."
                        result.pop_back();
                    }
                    else if (true == result.empty() || true == lastIsSpace || true == lastIsOpening)
                    {
                        // "Hello [sighs] there" -> "Hello there", "'[whispers] Hello'" -> "'Hello'"
                        while (i < size && ' ' == text[i])
                        {
                            ++i;
                        }
                    }
                    continue;
                }
            }
            result += text[i];
            ++i;
        }
        return trim(result);
    }

    // FNV-1a (64 bit) over the UTF-8 bytes of the trimmed English caption, as 16 hex digits.
    Ogre::String getVoiceKey(const Ogre::String& englishCaption)
    {
        // A typed "\n" in the text file and a real line break are the same caption (see unescape)
        const Ogre::String text = trim(unescape(englishCaption));
        if (true == text.empty())
        {
            return Ogre::String();
        }

        uint64_t value = 0xCBF29CE484222325ULL;
        for (size_t i = 0; i < text.size(); ++i)
        {
            value ^= static_cast<uint64_t>(static_cast<unsigned char>(text[i]));
            value *= 0x100000001B3ULL;
        }

        char buffer[17];
        std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(value));
        return Ogre::String(buffer);
    }

    // ---- voice helpers end ----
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

    Ogre::String TranslationModule::getVoiceFileName(const Ogre::String& englishCaption)
    {
        const Ogre::String key = getVoiceKey(englishCaption);
        if (true == key.empty())
        {
            return Ogre::String();
        }

        // E.g. "German_0123456789abcdef.ogg". The language is part of the name, because Ogre finds a resource by its file name only
        // and "English_..." and "German_..." must not collide.
        return this->getLanguage() + "_" + key + VOICE_FILE_EXTENSION;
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
        // Below a '# == Lax' (any speaker but NoTTS) the texts are spoken: the [audio tags] are removed there, so the caption
        // shows the plain text. Menus, HUD etc. (NoTTS) stay as they are, e.g. "[Action] to Skip".
        bool spokenBlock = false;

        while (std::getline(lines, line))
        {
            ++lineNumber;
            line = trim(line);
            if (true == line.empty())
            {
                continue;
            }

            if ('#' == line[0])
            {
                const Ogre::String speaker = getSpeakerMarker(line);
                if (false == speaker.empty())
            {
                    spokenBlock = false == isNoTtsSpeaker(speaker);
                }
                else if (true == isSectionHeader(line))
                {
                    spokenBlock = false;
                }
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
                englishText = unescape(true == spokenBlock ? stripAudioTags(rest) : rest);
                hasEnglishText = true;
            }
            else if (true == hasEnglishText)
            {
                const Ogre::String translatedText = unescape(true == spokenBlock ? stripAudioTags(rest) : rest);
                if (false == translatedText.empty())
                {
                    this->translations[englishText] = translatedText;
                }
                hasEnglishText = false;
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[TranslationModule] Loaded " + Ogre::StringConverter::toString(this->translations.size()) + " " + this->language + " translations from: " + filePathName);
    }

}; // namespace end
