#ifndef DOT_SCENE_IMPORT_MODULE_H
#define DOT_SCENE_IMPORT_MODULE_H

#include "main/Events.h"
#include "modules/GraphicsModule.h"
#include "modules/OgreRecastModule.h"
#include "utilities/rapidxml.hpp"

#include "utilities/LoadingIndicator.h"

namespace NOWA
{
    /**
     * @brief Exit ("door") of a scene, as needed for the mini map.
     */
    struct SceneExitInfo
    {
        SceneExitInfo() : position(Ogre::Vector3::ZERO), exitDirection(Ogre::Vector2::ZERO), isSecret(false)
        {
        }

        // Game object name of the exit - its location name, which the exits of other scenes refer to via 'TargetLocationName'.
        Ogre::String name;
        Ogre::Vector3 position;
        Ogre::Vector2 exitDirection;
        Ogre::String targetSceneName;
        Ogre::String targetLocationName;
        // ExitComponent 'Is Secret': no door gap on the exploration map, neither here nor at the exit it leads to.
        bool isSecret;
    };

    /**
     * @brief Lightweight description of a scene for the mini map: bounds, exits and the positions of all locations a player can arrive at.
     */
    struct SceneMapInfo
    {
        SceneMapInfo() :
            valid(false),
            hasBounds(false),
            mostLeftNearPosition(Ogre::Vector3(Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY)),
            mostRightFarPosition(Ogre::Vector3(Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY))
        {
        }

        Ogre::String sceneName;
        // False, if the scene file does not exist or could not be parsed.
        bool valid;
        // False, if the scene has never been saved with bounds (NOWA-Design calculates them when saving).
        bool hasBounds;
        Ogre::Vector3 mostLeftNearPosition;
        Ogre::Vector3 mostRightFarPosition;
        std::vector<SceneExitInfo> exits;
        // Positions of all game objects with an ExitComponent or a PlayerStartComponent, by game object name.
        std::map<Ogre::String, Ogre::Vector3> locationPositions;
    };

    /**
     * @class DotSceneImportModule
     * @brief This class is responsible for loading an external virtual environment
     */
    class EXPORTED DotSceneImportModule
    {
    public:
        friend class MiniMapModule;

    public:
        /**
         * @brief		Initializes thedot scene import module with minimal data
         * @Note		Only for usage if just snippets of XML must be loaded
         */
        DotSceneImportModule(Ogre::SceneManager* sceneManager);

        /**
         * @brief		Initializes the dot scene import module
         * @param[in]	sceneManager	The ogre scene manager to use
         * @param[in]	mainCamera		The main camera to use.
         * @param[in]	ogreNewt		The ogre newt physics to use			Hence, when a main camera is not specified here, a new one will be created from the given virtial environment with setting provided there.
         */
        DotSceneImportModule(Ogre::SceneManager* sceneManager, Ogre::Camera* mainCamera, OgreNewt::World* ogreNewt);

        virtual ~DotSceneImportModule();

        /**
         * @brief		Parses a scene XML to create the virtual environment for the game engine
         * @param[in]	projectName			The project name
         * @param[in]	sceneName			The scene name
         * @param[in]	resourceGroupName	The group name which leads to the scene name. The group name must be declared in a resource cfg file.
         *									FileSystem=../../media/Projects/JumpNRun1
         * @param[in]	sunLight			The outside configured sun light to use for terrain shading. If the sun light does not exist, when a terrain gets created a default configured sun light
         *									will be used.
         * @return		success				True, if scene could be parsed, else false
         */
        bool parseScene(const Ogre::String& projectName, const Ogre::String& sceneName, const Ogre::String& resourceGroupName, Ogre::Light* sunLight = nullptr);

        /**
         * @brief		Parses a scene XML to create the virtual environment for the game engine
         * @param[in]	projectName				The project name
         * @param[in]	sceneName				The scene name
         * @param[in]	savedGameFilePathName	The whole file path name of the saved game location.
         * @param[in]	resourceGroupName		The group name which leads to the scene name. The group name must be declared in a resource cfg file.
         * @param[in]	crypted					If a saved game snapshot shall be parsed, the user can say, whether everything is crypted and needs to be decoded.
         * @return		success					True, if scene could be parsed, else false
         */
        bool parseSceneSnapshot(const Ogre::String& projectName, const Ogre::String& sceneName, const Ogre::String& resourceGroupName, const Ogre::String& savedGameFilePathName, bool crypted = false);

        std::vector<unsigned long> parseGroup(const Ogre::String& fileName, const Ogre::String& resourceGroupName);

        /**
         * @brief		Parses a game object manually
         * @param[in]	name The game object name to parse.
         * @note			This function can called when e.g. a game object should be loaded again, or delayed or whatever.
         */
        bool parseGameObject(const Ogre::String& name);

        /**
         * @brief		Parses all game objects that are controlled by a certain client
         * @param[in]	controlledByClientID The id of the client.
         * @note			This function can called when e.g. a game objects should be loaded again, or delayed or whatever.
         */
        bool parseGameObjects(unsigned int controlledByClientID);

        /**
         * @brief		Parses the bounds of the scene
         * @return		mostLeftNearVector	The most left near position (3x Ogre::Math::POS_INFINITY if so far never calculated)
         *				mostRightFarVector	The most right far position (3x Ogre::Math::NEG_INFINITY if so far never calculated)
         */
        std::pair<Ogre::Vector3, Ogre::Vector3> parseBounds(void);

        /**
         * @brief		Parses the exit directions for this scene and the target scene to reach for that exit direction
         * @note		Each scene can have seveal exit directions.
         * @return		a list of vector2 for the exit direction and the target scene name to reach
         */
        std::vector<std::pair<Ogre::Vector2, Ogre::String>> parseExitDirectionsNextScenes(void);

        std::pair<bool, Ogre::Vector3> parseGameObjectPosition(unsigned long id);

        void processNodes(rapidxml::xml_node<>* xmlNode, Ogre::SceneNode* parent = nullptr, bool justSetValues = false);

        void processNode(rapidxml::xml_node<>* xmlNode, Ogre::SceneNode* parent = nullptr, bool justSetValues = false);

        void setMissingGameObjectIds(const std::vector<unsigned long>& missingGameObjectIds);

        Ogre::SceneManager* getSceneManager(void) const;

        Ogre::Camera* getMainCamera(void) const;

        /**
         * @brief		Gets the main sun light (if specified in scene editor)
         * @return		sunLight	The sun light to get
         * @Note		Attention: If no sun light has been specified, nullptr will be returned
         */
        Ogre::Light* getSunLight(void) const;

        /**
         * @brief		Gets whole project parameter (lights, scene, ogre newt, recast etc.)
         * @return		ProjectParameter	The project parameter to get
         */
        const ProjectParameter& getProjectParameter(void) const;

        /**
         * @brief		Sets whether dot scene import module will parse things as snapshot (nodes will not be re-created but reused etc.)
         * @param[in]	bIsSnapshot	The flag to set.
         * @note		Do not forget to reset the value after the parse operation.
         */
        void setIsSnapshot(bool bIsSnapshot);

        /**
         * @brief		Gets the parsed project and scene name. May be empty.
         * @note		Useful if a snapshot has been created, in order to identify to which scene the snapshot belongs.
         * @return		project, sceneName	The project and scene name to get
         */
        std::pair<Ogre::String, Ogre::String> getProjectAndSceneName(const Ogre::String& filePathName, bool decrypt);

        /**
         * @brief		Sets whether a loading indicator is shown while the scene is parsed.
         * @param[in]	show	True to show one.
         * @note		If no indicator was set via setLoadingIndicator(), a DotsTextLoadingIndicator
         *				is created internally and destroyed again afterwards.
         * @note		Attention: the indicator is only visible for as long as loading actually
         *				takes. A scene that parses in 300 ms will barely flash it. There is
         *				deliberately NO minimum display time - an artificial delay would work
         *				against the loading performance.
         */
        void setShowLoadingIndicator(bool show);

        /**
         * @brief		Sets which indicator to show.
         * @param[in]	indicator	The indicator, or nullptr to fall back to the internal default.
         * @note		Attention: ownership stays with the caller. The object must stay alive for
         *				as long as it can be used, i.e. across every parse call.
         */
        void setLoadingIndicator(ILoadingIndicator* indicator);

    protected:
        /**
         * @brief		Parses a scene XML to create the virtual environment for the game engine
         * @param[in]	sceneManager		The ogre scene manager to use
         * @param[in]	projectName			The project name
         * @param[in]	sceneName			The scene name
         * @param[in]	resourceGroupName	The group name which leads to the scene name. The group name must be declared in a resource cfg file.
         * @note			Only for MiniMapModule, because it knows, what it does
         */
        DotSceneImportModule(Ogre::SceneManager* sceneManager, const Ogre::String& projectName, const Ogre::String& sceneName, const Ogre::String& resourceGroupName);

        /**
         * @brief		Reads only what the mini map needs from the scene file: bounds, exits and arrival locations. Creates nothing.
         * @note		Only for MiniMapModule, requires the constructor above. Decodes an encrypted scene file, like parseScene does.
         * @return		sceneMapInfo	The scene info. 'valid' is false, if the scene file does not exist or could not be parsed.
         */
        SceneMapInfo parseSceneMapInfo(void);

        /**
         * @brief		Reads the whole scene file of 'scenePath' into content and decodes it, if the file is encrypted.
         * @return		success	False, if the file does not exist.
         */
        bool readSceneFileContent(std::string& content) const;

        void postInitData(void);

        bool internalParseScene(const Ogre::String& filePathName, bool crypted = false);

        /**
         * @brief		Parses a global scene to create the virtual environment for the game engine.
         * @param[in]	crypted		Whether the scene is crypted and must be decoded first.
         */
        bool parseGlobalScene(bool crypted = false);

        void processScene(rapidxml::xml_node<>* xmlRoot, bool justSetValues = false);
        void processResourceLocations(rapidxml::xml_node<>* xmlNode);
        void processEnvironment(rapidxml::xml_node<>* xmlNode);
        void processOgreNewt(rapidxml::xml_node<>* xmlNode);
        void processOgreRecast(rapidxml::xml_node<>* xmlNode);

        void findGameObjectId(rapidxml::xml_node<>*& propertyElement, unsigned long& missingGameObjectId);
        void processItem(rapidxml::xml_node<>* xmlNode, Ogre::SceneNode* parent, bool justSetValues = false);
        void processTerra(rapidxml::xml_node<>* xmlNode, Ogre::SceneNode* parent, bool justSetValues = false);
        void processOcean(rapidxml::xml_node<>* xmlNode, Ogre::SceneNode* parent, bool justSetValues = false);
        void processPlane(rapidxml::xml_node<>* xmlNode, Ogre::SceneNode* parent, bool justSetValues = false);

        Ogre::MeshPtr loadMeshV2Optimized(const Ogre::String& meshName, const Ogre::String& itemName, const Ogre::String& originalMeshFile);

        /**
         * @brief		Shows the loading indicator and makes sure something can be rendered at all.
         * @note		Attention: runs ON THE RENDER THREAD. If no workspace exists - which is the
         *				normal case, because the scene is destroyed before parsing - a temporary
         *				camera plus dummy workspace is created here, otherwise renderOneFrame would
         *				have nothing to draw into.
         */
        void beginLoadingIndicator(void);

        /**
         * @brief		Hides the loading indicator and removes the temporary camera again.
         * @note		Attention: runs ON THE RENDER THREAD, and must run even when parsing threw.
         */
        void endLoadingIndicator(void);

    private:
        void parseGameObjectDelegate(EventDataPtr eventData);

    protected:
        Ogre::SceneManager* sceneManager;
        Ogre::Camera* mainCamera;
        Ogre::String resourceGroupName;

        // Physics
        OgreNewt::World* ogreNewt;

        Ogre::String scenePath;
        Ogre::String savedGameFilePathName;
        std::list<Ogre::Vector2> pages;
        int pagesCount;
        bool needCollisionRebuild;
        Ogre::Light* sunLight;
        bool forceCreation;
        bool bSceneParsed;
        std::vector<unsigned long> parsedGameObjectIds;

        ProjectParameter projectParameter;

        Ogre::Vector3 mostLeftNearPosition;
        Ogre::Vector3 mostRightFarPosition;

        std::vector<unsigned long> missingGameObjectIds;
        bool bIsSnapshot;
        bool bNewScene;

        bool showLoadingIndicator;
        ILoadingIndicator* loadingIndicator;
        // Attention: only set when we created the default indicator ourselves and therefore have
        // to delete it again. An indicator handed in via setLoadingIndicator() is never deleted.
        ILoadingIndicator* ownedLoadingIndicator;
        Ogre::Camera* temporaryLoadingCamera;
    };

}; // namespace end

#endif