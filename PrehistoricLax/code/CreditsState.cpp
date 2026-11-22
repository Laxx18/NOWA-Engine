#include "NOWAPrecompiled.h"
#include "CreditsState.h"
#include "modules/TranslationModule.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>

namespace
{
	enum class LineType
	{
		LOGO,
		HEADING,
		TEXT,
		SPACE,
		FINAL
	};

	struct CreditsLine
	{
		LineType type;
		const char* text;
	};

	// The credits. Authors that must be named (CC BY) are taken from THIRD_PARTY_LICENSES.md, the full list ships as THIRD_PARTY_LICENSES.txt.
	const CreditsLine CREDITS_LINES[] =
	{
		{ LineType::LOGO, "" },
		{ LineType::SPACE, "" },
		{ LineType::HEADING, "A game by" },
		{ LineType::TEXT, "Lax" },
		{ LineType::SPACE, "" },
		{ LineType::HEADING, "Game design, programming, levels" },
		{ LineType::TEXT, "Lax" },
		{ LineType::SPACE, "" },
		{ LineType::HEADING, "Engine" },
		{ LineType::TEXT, "NOWA-Engine by Lax" },
		{ LineType::SPACE, "" },
		{ LineType::HEADING, "Sound effects" },
		{ LineType::TEXT, "Own recordings by Lax" },
		{ LineType::TEXT, "Speech and piano sounds: Lax, synthesized with the help of Claude (AI)" },
		{ LineType::TEXT, "jobro, Sadiquecat, Groadr, phpina, xtrgamr, ajanhallinta (CC BY 3.0)" },
		{ LineType::TEXT, "F.M.Audio, AUDACITIER, PaladinVII (CC BY 4.0)" },
		{ LineType::TEXT, "MrFossy, DeltaCode, Wenpire, coolestbfdifan, Leszek_Szary," },
		{ LineType::TEXT, "qubodup, Reitanna, drogos, milton. (CC0)" },
		{ LineType::TEXT, "all from freesound.org" },
		{ LineType::TEXT, "Crickets: Pixabay" },
		{ LineType::SPACE, "" },
		{ LineType::HEADING, "Graphics" },
		{ LineType::TEXT, "Backgrounds: GameArt2D" },
		{ LineType::TEXT, "Meadow backgrounds, level textures and piano: Lax," },
		{ LineType::TEXT, "procedurally generated with the help of Claude (AI)" },
		{ LineType::TEXT, "Axe: bevouliin.com (CC BY 3.0)" },
		{ LineType::TEXT, "Bombs: Code Inferno Games (CC BY 3.0)" },
		{ LineType::TEXT, "Sun texture: textures4photoshop.com" },
		{ LineType::TEXT, "Moon texture: picjumbo.com" },
		{ LineType::TEXT, "Terrain: Nobiax / yughues, CryHam, ambientCG (CC0)" },
		{ LineType::SPACE, "" },
		{ LineType::HEADING, "Models" },
		{ LineType::TEXT, "Toon characters: dogzerx" },
		{ LineType::TEXT, "3DRT and the artists of CGTrader and TurboSquid" },
		{ LineType::TEXT, "Date palm: evolveduk (CC BY 4.0)" },
		{ LineType::TEXT, "Birch tree and plants: Crystal Hammer, Stunt Rally (CC BY-SA 3.0)" },
		{ LineType::TEXT, "Tree textures: yughues, bart" },
		{ LineType::SPACE, "" },
		{ LineType::HEADING, "Fonts" },
		{ LineType::TEXT, "Blue Highway: Ray Larabie (Typodermic Fonts)" },
		{ LineType::TEXT, "Inconsolata: Raph Levien" },
		{ LineType::TEXT, "DejaVu fonts team" },
		{ LineType::SPACE, "" },
		{ LineType::HEADING, "Powered by" },
		{ LineType::TEXT, "Ogre-Next: Torus Knot Software / OGRE Team" },
		{ LineType::TEXT, "Newton Dynamics 4: Julio Jerez, Alain Suero" },
		{ LineType::TEXT, "MyGUI: MyGUI Team" },
		{ LineType::TEXT, "OpenAL Soft, OgreAL, Lua, luabind, OIS" },
		{ LineType::TEXT, "ParticleUniverse, Recast & Detour, Boost" },
		{ LineType::TEXT, "and many more, see THIRD_PARTY_LICENSES.txt" },
		{ LineType::SPACE, "" },
		{ LineType::SPACE, "" },
		{ LineType::FINAL, "Thanks for playing!" }
	};

	const size_t CREDITS_LINE_COUNT = sizeof(CREDITS_LINES) / sizeof(CREDITS_LINES[0]);

	// The highscores come right before "Thanks for playing!": the last SPACE, SPACE and FINAL of CREDITS_LINES stay at the end.
	const size_t CREDITS_TAIL_COUNT = 3;

	// One line as it is shown. Fixed lines are translated, the lines of the highscores (names, times) are not.
	struct ShownLine
	{
		LineType type;
		Ogre::String text;
		bool translate;
	};

	// The highscores of all players on this computer, written by recordHighscore in init.lua when the final boss is defeated:
	// one run per line in the folder of the save games, name;seconds;coins;difficulty;date;meters (meters missing in older lines)
	const Ogre::String HIGHSCORE_FILE_NAME = "highscores";
	const Ogre::String HIGHSCORE_FILE_ENDING = ".txt";
	const size_t HIGHSCORE_COUNT = 5;

	struct HighscoreEntry
	{
		Ogre::String name;
		long seconds;
		long coins;
		Ogre::String difficulty;
		Ogre::String date;
		long meters = 0;
	};

	std::vector<Ogre::String> splitHighscoreLine(const Ogre::String& line)
	{
		// Not Ogre::StringUtil::split: it drops empty fields, then the columns would shift
		std::vector<Ogre::String> parts;
		size_t start = 0;
		while (true)
		{
			const size_t end = line.find(';', start);
			if (Ogre::String::npos == end)
			{
				parts.push_back(line.substr(start));
				break;
			}
			parts.push_back(line.substr(start, end - start));
			start = end + 1;
		}
		return parts;
	}

	std::vector<HighscoreEntry> readHighscores(void)
	{
		std::vector<HighscoreEntry> entries;

		std::ifstream file(NOWA::Core::getSingletonPtr()->getSaveFilePathName(HIGHSCORE_FILE_NAME, HIGHSCORE_FILE_ENDING));
		if (false == file.is_open())
		{
			return entries;
		}

		std::string line;
		while (std::getline(file, line))
		{
			line.erase(std::remove(line.begin(), line.end(), '\r'), line.end());
			const std::vector<Ogre::String> parts = splitHighscoreLine(line);
			// 5 fields: a line of an older version without the walked distance, 6 fields with it.
			if ((parts.size() != 5 && parts.size() != 6) || true == parts[0].empty() || true == parts[1].empty() || true == parts[2].empty())
			{
				continue;
			}

			HighscoreEntry entry;
			entry.name = parts[0];
			entry.seconds = std::strtol(parts[1].c_str(), nullptr, 10);
			entry.coins = std::strtol(parts[2].c_str(), nullptr, 10);
			entry.difficulty = parts[3];
			entry.date = parts[4];
			if (parts.size() > 5)
			{
				entry.meters = std::strtol(parts[5].c_str(), nullptr, 10);
			}
			entries.push_back(entry);
		}
		return entries;
	}

	// The same order as in init.lua: fastest first, the same time -> the older run in front
	bool isFasterRun(const HighscoreEntry& a, const HighscoreEntry& b)
	{
		if (a.seconds != b.seconds)
		{
			return a.seconds < b.seconds;
		}
		return a.date < b.date;
	}

	// Most coins first, the same coins -> the faster run in front
	bool hasMoreCoins(const HighscoreEntry& a, const HighscoreEntry& b)
	{
		if (a.coins != b.coins)
		{
			return a.coins > b.coins;
		}
		return isFasterRun(a, b);
	}

	// The longest way first, the same distance -> the faster run in front
	bool hasWalkedFurther(const HighscoreEntry& a, const HighscoreEntry& b)
	{
		if (a.meters != b.meters)
		{
			return a.meters > b.meters;
		}
		return isFasterRun(a, b);
	}

	// 1234 -> "1.2 km", 87 -> "87 m", like formatWalkedDistance in init.lua
	Ogre::String formatWalkedDistance(long meters)
	{
		if (meters < 0)
		{
			meters = 0;
		}
		char buffer[32];
		if (meters >= 1000)
		{
			std::snprintf(buffer, sizeof(buffer), "%.1f km", static_cast<double>(meters) / 1000.0);
		}
		else
		{
			std::snprintf(buffer, sizeof(buffer), "%ld m", meters);
		}
		return Ogre::String(buffer);
	}

	// 3725 seconds -> "1:02:05", like formatPlayTime in init.lua
	Ogre::String formatPlayTime(long seconds)
	{
		if (seconds < 0)
		{
			seconds = 0;
		}
		char buffer[32];
		std::snprintf(buffer, sizeof(buffer), "%ld:%02ld:%02ld", seconds / 3600, (seconds % 3600) / 60, seconds % 60);
		return Ogre::String(buffer);
	}

	// "1. Lax   0:58:12  (Hard)"
	Ogre::String formatHighscoreLine(size_t rank, const HighscoreEntry& entry, const Ogre::String& value)
	{
		Ogre::String line = Ogre::StringConverter::toString(static_cast<unsigned int>(rank)) + ". " + entry.name + "   " + value;
		if ("Hard" == entry.difficulty)
		{
			line += "  (" + NOWA::TranslationModule::getInstance()->translate("Hard") + ")";
		}
		return line;
	}

	enum class HighscoreKind
	{
		TIME,
		COINS,
		DISTANCE
	};

	void appendHighscoreList(std::vector<ShownLine>& lines, std::vector<HighscoreEntry> entries, const char* heading, HighscoreKind kind)
	{
		if (HighscoreKind::COINS == kind)
		{
			std::stable_sort(entries.begin(), entries.end(), hasMoreCoins);
		}
		else if (HighscoreKind::DISTANCE == kind)
		{
			std::stable_sort(entries.begin(), entries.end(), hasWalkedFurther);
		}
		else
		{
			std::stable_sort(entries.begin(), entries.end(), isFasterRun);
		}

		lines.push_back({ LineType::SPACE, "", false });
		lines.push_back({ LineType::HEADING, heading, true });
		for (size_t i = 0; i < entries.size() && i < HIGHSCORE_COUNT; i++)
		{
			Ogre::String value;
			if (HighscoreKind::COINS == kind)
			{
				value = Ogre::StringConverter::toString(static_cast<int>(entries[i].coins));
			}
			else if (HighscoreKind::DISTANCE == kind)
			{
				value = formatWalkedDistance(entries[i].meters);
			}
			else
			{
				value = formatPlayTime(entries[i].seconds);
			}
			lines.push_back({ LineType::TEXT, formatHighscoreLine(i + 1, entries[i], value), false });
		}
	}

	// The credits and, if at least one run has been finished, the best times and the most coins before "Thanks for playing!"
	std::vector<ShownLine> buildShownLines(void)
	{
		std::vector<ShownLine> lines;
		const size_t tailStart = CREDITS_LINE_COUNT - CREDITS_TAIL_COUNT;

		for (size_t i = 0; i < tailStart; i++)
		{
			lines.push_back({ CREDITS_LINES[i].type, CREDITS_LINES[i].text, true });
		}

		const std::vector<HighscoreEntry> entries = readHighscores();
		if (false == entries.empty())
		{
			appendHighscoreList(lines, entries, "Best times", HighscoreKind::TIME);
			appendHighscoreList(lines, entries, "Most coins", HighscoreKind::COINS);
			// Only when at least one finished run has a distance (lines of older versions have none).
			bool anyDistance = false;
			for (const auto& entry : entries)
			{
				if (entry.meters > 0)
				{
					anyDistance = true;
					break;
				}
			}
			if (true == anyDistance)
			{
				appendHighscoreList(lines, entries, "Longest way", HighscoreKind::DISTANCE);
			}
		}

		for (size_t i = tailStart; i < CREDITS_LINE_COUNT; i++)
		{
			lines.push_back({ CREDITS_LINES[i].type, CREDITS_LINES[i].text, true });
		}
		return lines;
	}

	// Sizes in pixels for a 1080 pixel high window, scaled to the real window height
	const Ogre::Real REFERENCE_HEIGHT = 1080.0f;
	const Ogre::Real HEADING_FONT_HEIGHT = 34.0f;
	const Ogre::Real TEXT_FONT_HEIGHT = 30.0f;
	const Ogre::Real FINAL_FONT_HEIGHT = 56.0f;
	const Ogre::Real LINE_SPACING = 1.45f;
	const Ogre::Real SPACE_HEIGHT = 50.0f;
	// The logo image (1280x720, transparent) is shown with this width
	const Ogre::Real LOGO_WIDTH = 760.0f;
	const Ogre::Real LOGO_HEIGHT = LOGO_WIDTH * 720.0f / 1280.0f;
	const Ogre::String LOGO_TEXTURE = "CreditsLogo.png";

	// Pixels per second at 1080
	const Ogre::Real SCROLL_SPEED = 70.0f;
	const Ogre::Real FAST_FACTOR = 5.0f;
	const Ogre::Real BACKWARDS_FACTOR = -4.0f;
	const Ogre::Real WHEEL_PIXELS = 0.6f;
	// When "Thanks for playing!" is in the middle of the screen, it stays this long, then it goes back to the menu
	const Ogre::Real END_HOLD_DURATION = 4.0f;

	const MyGUI::Colour HEADING_COLOUR(1.0f, 0.62f, 0.22f);
	const MyGUI::Colour TEXT_COLOUR(0.95f, 0.9f, 0.8f);
	const MyGUI::Colour SHADOW_COLOUR(0.05f, 0.03f, 0.01f);
}

CreditsState::CreditsState()
	: NOWA::AppState(),
	backgroundImage(nullptr),
	canvas(nullptr),
	windowHeight(0),
	canvasHeight(0),
	scrollY(0.0f),
	endTime(0.0f),
	wheelDelta(0),
	padBackWasDown(false),
	pointerWasVisible(true),
	backRequested(false),
	stateChangeRequested(false)
{
	// Do not initialize here anything! Do it in the 'start' function, because due to performance reasons, an AppState will not be destroyed when changed to another one.
}

void CreditsState::enter(void)
{
	this->backgroundImage = nullptr;
	this->canvas = nullptr;
	this->windowHeight = 0;
	this->canvasHeight = 0;
	this->scrollY = 0.0f;
	this->endTime = 0.0f;
	this->wheelDelta.store(0);
	// True, so that the B press which may still be held from the menu does not close the credits at once
	this->padBackWasDown = true;
	this->pointerWasVisible = true;
	this->backRequested.store(false);
	this->stateChangeRequested = false;

	Ogre::LogManager::getSingletonPtr()->logMessage("Entering CreditsState...");

	// Attention: currentSceneName is intentionally left empty, like in ConfigurationState. AppState::enter() then takes the scene-less branch,
	// creates scene manager, camera and workspace and calls this->start(sceneParameter) on the logic thread.
	NOWA::AppState::enter();
}

void CreditsState::start(const NOWA::SceneParameter& sceneParameter)
{
	this->sceneManager = sceneParameter.sceneManager;
	this->camera = sceneParameter.mainCamera;

	NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
	{
		this->setupWidgets();
	};
	NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CreditsState::start");
}

void CreditsState::exit(void)
{
	Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CreditsState] Leaving...");

	NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
	{
		this->destroyWidgets();
	};
	NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CreditsState::exit");

	NOWA::AppState::exit();
}

void CreditsState::setupWidgets(void)
{
	NOWA::Core::getSingletonPtr()->setSceneManagerForMyGuiPlatform(this->sceneManager);

	const int windowWidth = static_cast<int>(NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->getWidth());
	this->windowHeight = static_cast<int>(NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->getHeight());
	const Ogre::Real scale = static_cast<Ogre::Real>(this->windowHeight) / REFERENCE_HEIGHT;

	this->backgroundImage = MyGUI::Gui::getInstancePtr()->createWidget<MyGUI::ImageBox>("ImageBox", MyGUI::IntCoord(0, 0, windowWidth, this->windowHeight), MyGUI::Align::Default, "Overlapped", "CreditsStateBackground");
	this->backgroundImage->setImageTexture("PresentsBackground.png");
	this->backgroundImage->setNeedMouseFocus(false);

	const std::vector<ShownLine> shownLines = buildShownLines();

	// First the height of all lines, so that the canvas can be created with its final size. Children outside of their parent would be clipped.
	int totalHeight = 0;
	for (size_t i = 0; i < shownLines.size(); i++)
	{
		switch (shownLines[i].type)
		{
		case LineType::LOGO: totalHeight += static_cast<int>(LOGO_HEIGHT * scale); break;
		case LineType::HEADING: totalHeight += static_cast<int>(HEADING_FONT_HEIGHT * LINE_SPACING * scale); break;
		case LineType::TEXT: totalHeight += static_cast<int>(TEXT_FONT_HEIGHT * LINE_SPACING * scale); break;
		case LineType::SPACE: totalHeight += static_cast<int>(SPACE_HEIGHT * scale); break;
		case LineType::FINAL: totalHeight += static_cast<int>(FINAL_FONT_HEIGHT * LINE_SPACING * scale); break;
		}
	}
	this->canvasHeight = totalHeight;

	// Starts below the window and moves up
	this->scrollY = static_cast<Ogre::Real>(this->windowHeight);

	this->canvas = this->backgroundImage->createWidget<MyGUI::Widget>("PanelEmpty", MyGUI::IntCoord(0, this->windowHeight, windowWidth, totalHeight), MyGUI::Align::Default, "CreditsStateCanvas");
	this->canvas->setNeedMouseFocus(false);

	int posY = 0;
	for (size_t i = 0; i < shownLines.size(); i++)
	{
		const ShownLine& line = shownLines[i];

		if (LineType::LOGO == line.type)
		{
			const int logoWidth = static_cast<int>(LOGO_WIDTH * scale);
			const int logoHeight = static_cast<int>(LOGO_HEIGHT * scale);
			MyGUI::ImageBox* logo = this->canvas->createWidget<MyGUI::ImageBox>("ImageBox", MyGUI::IntCoord((windowWidth - logoWidth) / 2, posY, logoWidth, logoHeight), MyGUI::Align::Default);
			logo->setImageTexture(LOGO_TEXTURE);
			logo->setNeedMouseFocus(false);
			posY += logoHeight;
			continue;
		}

		if (LineType::SPACE == line.type)
		{
			posY += static_cast<int>(SPACE_HEIGHT * scale);
			continue;
		}

		Ogre::Real fontHeight = TEXT_FONT_HEIGHT;
		MyGUI::Colour colour = TEXT_COLOUR;
		if (LineType::HEADING == line.type)
		{
			fontHeight = HEADING_FONT_HEIGHT;
			colour = HEADING_COLOUR;
		}
		else if (LineType::FINAL == line.type)
		{
			fontHeight = FINAL_FONT_HEIGHT;
			colour = HEADING_COLOUR;
		}

		const int lineHeight = static_cast<int>(fontHeight * LINE_SPACING * scale);

		MyGUI::TextBox* textBox = this->canvas->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(0, posY, windowWidth, lineHeight), MyGUI::Align::Default);
		textBox->setFontHeight(static_cast<int>(fontHeight * scale));
		textBox->setTextAlign(MyGUI::Align::Center);
		textBox->setTextColour(colour);
		textBox->setTextShadow(true);
		textBox->setTextShadowColour(SHADOW_COLOUR);
		// In the language of the player, see Translations/<Language>.txt. Not the names and times of the highscores.
		textBox->setCaption(true == line.translate ? NOWA::TranslationModule::getInstance()->translate(line.text) : line.text);
		textBox->setNeedMouseFocus(false);

		posY += lineHeight;
	}

	this->pointerWasVisible = MyGUI::PointerManager::getInstancePtr()->isVisible();
	MyGUI::PointerManager::getInstancePtr()->setVisible(false);
}

void CreditsState::destroyWidgets(void)
{
	if (nullptr != this->backgroundImage)
	{
		// Destroys the canvas and all lines too, because they are children
		MyGUI::Gui::getInstancePtr()->destroyWidget(this->backgroundImage);
		this->backgroundImage = nullptr;
		this->canvas = nullptr;
	}

	MyGUI::PointerManager::getInstancePtr()->setVisible(this->pointerWasVisible);
}

Ogre::Real CreditsState::readSpeedFactor(void)
{
	const auto& keyboard = NOWA::InputDeviceCore::getSingletonPtr()->getKeyboard();

	bool fast = keyboard->isKeyDown(OIS::KC_DOWN) || keyboard->isKeyDown(OIS::KC_SPACE) || keyboard->isKeyDown(OIS::KC_RETURN);
	bool backwards = keyboard->isKeyDown(OIS::KC_UP);

	std::vector<NOWA::InputDeviceModule*> joystickModules = NOWA::InputDeviceCore::getSingletonPtr()->getJoystickInputDeviceModules();
	for (size_t i = 0; i < joystickModules.size(); i++)
	{
		if (nullptr == joystickModules[i])
		{
			continue;
		}
		if (true == joystickModules[i]->isActionDown(NOWA::InputDeviceModule::DOWN) || true == joystickModules[i]->isActionDown(NOWA::InputDeviceModule::JUMP))
		{
			fast = true;
		}
		if (true == joystickModules[i]->isActionDown(NOWA::InputDeviceModule::UP))
		{
			backwards = true;
		}
	}

	if (true == backwards)
	{
		return BACKWARDS_FACTOR;
	}
	return true == fast ? FAST_FACTOR : 1.0f;
}

bool CreditsState::readPadBack(void)
{
	std::vector<NOWA::InputDeviceModule*> joystickModules = NOWA::InputDeviceCore::getSingletonPtr()->getJoystickInputDeviceModules();
	for (size_t i = 0; i < joystickModules.size(); i++)
	{
		if (nullptr != joystickModules[i] && true == joystickModules[i]->isActionDown(NOWA::InputDeviceModule::ACTION))
		{
			return true;
		}
	}
	return false;
}

void CreditsState::update(Ogre::Real dt)
{
	NOWA::AppState::update(dt);

	if (true == this->stateChangeRequested)
	{
		return;
	}

	if (true == this->backRequested.load())
	{
		this->stateChangeRequested = true;
		// Pushed by the menu (Menu_MainGameObject.lua), so popped again. changeAppState(MenuState) would put the MenuState a second time on the stack
		// and the next pop would resume an already exited MenuState (sceneManager == nullptr -> crash), see ConfigurationState::buttonHit
		this->popAppState();
	}
}

void CreditsState::renderUpdate(Ogre::Real dt)
{
	const auto& keyboard = NOWA::InputDeviceCore::getSingletonPtr()->getKeyboard();

	if (keyboard->isKeyDown(OIS::KC_F4) && keyboard->isKeyDown(OIS::KC_LMENU))
	{
		this->bQuit = true;
		return;
	}

	NOWA::AppState::renderUpdate(dt);

	// B goes back, but only a new press: B may still be held from the menu
	const bool padBackIsDown = this->readPadBack();
	if (true == padBackIsDown && false == this->padBackWasDown)
	{
		this->backRequested.store(true);
	}
	this->padBackWasDown = padBackIsDown;

	// renderUpdate runs on the render thread, so the canvas can be moved directly, smooth with every frame
	if (nullptr == this->canvas || true == this->backRequested.load())
	{
		return;
	}

	const Ogre::Real scale = static_cast<Ogre::Real>(this->windowHeight) / REFERENCE_HEIGHT;

	this->scrollY -= SCROLL_SPEED * scale * this->readSpeedFactor() * dt;
	this->scrollY += static_cast<Ogre::Real>(this->wheelDelta.exchange(0)) * WHEEL_PIXELS * scale;

	// Not further down than the start, not further up than the last line in the middle of the screen
	const Ogre::Real lastLineHeight = FINAL_FONT_HEIGHT * LINE_SPACING * scale;
	const Ogre::Real endY = static_cast<Ogre::Real>(this->windowHeight) * 0.5f - static_cast<Ogre::Real>(this->canvasHeight) + lastLineHeight * 0.5f;
	const Ogre::Real startY = static_cast<Ogre::Real>(this->windowHeight);

	if (this->scrollY > startY)
	{
		this->scrollY = startY;
	}

	if (this->scrollY <= endY)
	{
		this->scrollY = endY;
		this->endTime += dt;
		if (this->endTime >= END_HOLD_DURATION)
		{
			this->backRequested.store(true);
		}
	}
	else
	{
		this->endTime = 0.0f;
	}

	this->canvas->setPosition(0, static_cast<int>(this->scrollY));
}

bool CreditsState::keyPressed(const OIS::KeyEvent& keyEventRef)
{
	NOWA::Core::getSingletonPtr()->keyPressed(keyEventRef);

	if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
	{
		return true;
	}

	switch (keyEventRef.key)
	{
	case OIS::KC_ESCAPE:
	case OIS::KC_BACK:
	{
		this->backRequested.store(true);
		return true;
	}
	case OIS::KC_TAB:
	{
		if (GetAsyncKeyState(KF_ALTDOWN))
		{
			NOWA::Core::getSingletonPtr()->moveWindowToTaskbar();
		}
		return true;
	}
	default:
	{
		return true;
	}
	}
}

bool CreditsState::keyReleased(const OIS::KeyEvent& keyEventRef)
{
	NOWA::Core::getSingletonPtr()->keyReleased(keyEventRef);
	return true;
}

bool CreditsState::mouseMoved(const OIS::MouseEvent& evt)
{
	NOWA::Core::getSingletonPtr()->mouseMoved(evt);

	// Wheel up (positive) moves the credits back down, like scrolling a page
	if (0 != evt.state.Z.rel)
	{
		this->wheelDelta.fetch_add(evt.state.Z.rel);
	}
	return true;
}

bool CreditsState::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
	NOWA::Core::getSingletonPtr()->mousePressed(evt, id);

	if (OIS::MB_Right == id)
	{
		this->backRequested.store(true);
	}
	return true;
}

bool CreditsState::mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
	NOWA::Core::getSingletonPtr()->mouseReleased(evt, id);
	return true;
}

bool CreditsState::axisMoved(const OIS::JoyStickEvent& evt, int axis)
{
	return true;
}

bool CreditsState::buttonPressed(const OIS::JoyStickEvent& evt, int button)
{
	// The buttons are read with isActionDown in renderUpdate, so that the mapping of the gamepad (Steam Deck, Xbox) is used
	return true;
}

bool CreditsState::buttonReleased(const OIS::JoyStickEvent& evt, int button)
{
	return true;
}
