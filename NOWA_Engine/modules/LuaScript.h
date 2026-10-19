#ifndef LUA_SCRIPT_H_
#define LUA_SCRIPT_H_

#include "defines.h"
#include <luabind/luabind.hpp>
#include <sstream>

namespace NOWA
{
    class EXPORTED LuaScript
    {
    public:
        /*
         * @brief	Creates the lua script.
         * @param[in] name				The name of the lua script.
         * @param[in] scriptPathName		The lua script file path name to set.
         * @param[in] isGlobal			Sets whether the lua script is part of a global game object, which is used for all scenes in the project.
         *								In this case, the lua script will not be located in the scene folder, but in the parent project folder for all scenes.
         * @param[in] scriptContent		The optional script lua content as string.
         */
        LuaScript(const Ogre::String& name, const Ogre::String& scriptPathName, bool isGlobal, const Ogre::String& scriptContent = Ogre::String());

        ~LuaScript();

    public:
        inline const Ogre::String& getScriptName(void)
        {
            return this->scriptPathName;
        }

        inline const Ogre::String& getName(void)
        {
            return this->name;
        }

        inline bool isCompiled(void)
        {
            return this->compiled;
        }

        inline const luabind::object& getCompiledScriptReference(void)
        {
            return this->compiledScript;
        }

        inline const luabind::object& getCompiledStateScriptReference(void)
        {
            return this->compiledStateScript;
        }

        void setScriptFile(const Ogre::String& scriptFile);

        void setScriptContent(const Ogre::String& scriptContent);

        Ogre::String getScriptContent(void) const;

        void setScriptFilePathName(const Ogre::String& scriptFilePathName);

        Ogre::String getScriptFilePathName(void) const;

        void setInterfaceFunctionsTemplate(const Ogre::String& strInterfaceFunctionsTemplate);

        Ogre::String getInterfaceFunctionsTemplate(void) const;

        void callTableFunction(const Ogre::String& functionName)
        {
            if (true == functionName.empty() || false == this->isCompiled())
            {
                return;
            }

            if (this->compiledScript.is_valid())
            {
                try
                {
                    // Call the entry method of the new state
                    auto state = this->compiledScript[functionName];
                    if (state)
                    {
                        state();
                    }
                }
                catch (luabind::error& error)
                {
                    this->printErrorMessage(functionName, error);
                }
            }
            else
            {
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[LuaScript] Caught error in 'callTableFunction' for function name: '" + functionName + "' because the script has not been compiled and is invalid.");
            }
        }

        template <typename PARAM1> void callTableFunction(const Ogre::String& functionName, PARAM1 param1)
        {
            if (true == functionName.empty() || false == this->isCompiled())
            {
                return;
            }

            if (this->compiledScript.is_valid())
            {
                try
                {
                    // Call the entry method of the new state
                    auto function = this->compiledScript[functionName];
                    if (function)
                    {
                        function(param1);
                    }
                }
                catch (luabind::error& error)
                {
                    this->printErrorMessage(functionName, error);
                }
            }
            else
            {
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[LuaScript] Caught error in 'callTableFunction' for function name: '" + functionName + "' because the script has not been compiled and is invalid.");
            }
        }

        template <typename PARAM1, typename PARAM2> void callTableFunction(const Ogre::String& functionName, PARAM1 param1, PARAM2 param2)
        {
            if (true == functionName.empty() || false == this->isCompiled())
            {
                return;
            }

            if (this->compiledScript.is_valid())
            {
                try
                {
                    // Call the entry method of the new state
                    auto function = this->compiledScript[functionName];
                    if (function)
                    {
                        function(param1, param2);
                    }
                }
                catch (luabind::error& error)
                {
                    this->printErrorMessage(functionName, error);
                }
            }
            else
            {
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[LuaScript] Caught error in 'callTableFunction' for function name: '" + functionName + "' because the script has not been compiled and is invalid.");
            }
        }

        template <typename PARAM1, typename PARAM2, typename PARAM3> void callTableFunction(const Ogre::String& functionName, PARAM1 param1, PARAM2 param2, PARAM3 param3)
        {
            if (true == functionName.empty() || false == this->isCompiled())
            {
                return;
            }

            if (this->compiledScript.is_valid())
            {
                try
                {
                    // Call the entry method of the new state
                    auto function = this->compiledScript[functionName];
                    if (function)
                    {
                        function(param1, param2, param3);
                    }
                }
                catch (luabind::error& error)
                {
                    this->printErrorMessage(functionName, error);
                }
            }
            else
            {
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[LuaScript] Caught error in 'callTableFunction' for function name: '" + functionName + "' because the script has not been compiled and is invalid.");
            }
        }

        template <typename PARAM1, typename PARAM2, typename PARAM3, typename PARAM4> void callTableFunction(const Ogre::String& functionName, PARAM1 param1, PARAM2 param2, PARAM3 param3, PARAM4 param4)
        {
            if (true == functionName.empty() || false == this->isCompiled())
            {
                return;
            }

            if (this->compiledScript.is_valid())
            {
                try
                {
                    // Call the entry method of the new state
                    auto function = this->compiledScript[functionName];
                    if (function)
                    {
                        function(param1, param2, param3, param4);
                    }
                }
                catch (luabind::error& error)
                {
                    this->printErrorMessage(functionName, error);
                }
            }
            else
            {
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[LuaScript] Caught error in 'callTableFunction' for function name: '" + functionName + "' because the script has not been compiled and is invalid.");
            }
        }

        template <typename PARAM1, typename PARAM2, typename PARAM3, typename PARAM4, typename PARAM5> void callTableFunction(const Ogre::String& functionName, PARAM1 param1, PARAM2 param2, PARAM3 param3, PARAM4 param4, PARAM5 param5)
        {
            if (true == functionName.empty() || false == this->isCompiled())
            {
                return;
            }

            if (this->compiledScript.is_valid())
            {
                try
                {
                    // Call the entry method of the new state
                    auto function = this->compiledScript[functionName];
                    if (function)
                    {
                        function(param1, param2, param3, param4, param5);
                    }
                }
                catch (luabind::error& error)
                {
                    this->printErrorMessage(functionName, error);
                }
            }
            else
            {
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[LuaScript] Caught error in 'callTableFunction' for function name: '" + functionName + "' because the script has not been compiled and is invalid.");
            }
        }

        template <typename PARAM1, typename PARAM2, typename PARAM3, typename PARAM4, typename PARAM5, typename PARAM6>
        void callTableFunction(const Ogre::String& functionName, PARAM1 param1, PARAM2 param2, PARAM3 param3, PARAM4 param4, PARAM5 param5, PARAM6 param6)
        {
            if (true == functionName.empty() || false == this->isCompiled())
            {
                return;
            }

            if (this->compiledScript.is_valid())
            {
                try
                {
                    // Call the entry method of the new state
                    auto function = this->compiledScript[functionName];
                    if (function)
                    {
                        function(param1, param2, param3, param4, param5, param6);
                    }
                }
                catch (luabind::error& error)
                {
                    this->printErrorMessage(functionName, error);
                }
            }
            else
            {
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[LuaScript] Caught error in 'callTableFunction' for function name: '" + functionName + "' because the script has not been compiled and is invalid.");
            }
        }

        /**
         * @brief		Calls the 'update' function of the script table with the given delta time.
         *				Same as callTableFunction("update", dt), but the function is looked up only once and then kept,
         *				instead of searching the table by name every frame. The kept function is dropped again when the
         *				script is decompiled or its lua environment is created anew.
         * @param[in]	dt	The delta time in seconds
         */
        void callUpdateFunction(Ogre::Real dt);

        void setIsGlobal(bool isGlobal);

        bool getIsGlobal(void) const;

        void compile(void);

        void decompile(void);

        bool hasCompileError(void) const;

        bool createLuaEnvironmentForFunction(const Ogre::String& functionName);

        bool createLuaEnvironmentForTable(const Ogre::String& tableName);

        bool createLuaEnvironmentForStateTable(const Ogre::String& tableName);

        void registerLuaApiTableFunction(const Ogre::String& className, const Ogre::String& description, const Ogre::String& functionName, const Ogre::String& param1 = Ogre::String(), const Ogre::String& param2 = Ogre::String(),
            const Ogre::String& param3 = Ogre::String());

        void registerLuaApiTableReturnFunction(const Ogre::String& className, const Ogre::String& description, const Ogre::String& functionName, const Ogre::String& returnType, const Ogre::String& param1 = Ogre::String(),
            const Ogre::String& param2 = Ogre::String(), const Ogre::String& param3 = Ogre::String());

    public:
        /**
         * @brief		Hard runtime check that the CURRENT thread is the engine's
         *				logic/main thread - the only thread allowed to touch Lua/
         *				luabind state. Unlike assert(), this is NEVER compiled out,
         *				not even in Release builds: a cross-thread touch does not
         *				crash at the violation site, it silently corrupts the
         *				shared lua_State, and the resulting symptoms then show up
         *				much later, in completely unrelated code (a crash deep
         *				inside luabind::push_new_instance for one GameObject;
         *				luabind reporting the wrong overload "candidates" for a
         *				totally different function - both actually observed from
         *				this exact bug class). Failing loudly and immediately at
         *				the real violation is far cheaper than debugging the
         *				aftermath.
         * @param[in]	callerContext	A short string identifying the call site,
         *								normally just pass __FUNCTION__ via the
         *								NOWA_ASSERT_LOGIC_THREAD() macro below
         *								rather than calling this directly.
         */
        static void assertLogicThread(const char* callerContext);

    private:
        void errorHandler();

        bool checkLuaFile(const Ogre::String& luaScriptFilePathName);

        void printErrorMessage(const Ogre::String& functionName, luabind::error& error);

    private:
        Ogre::String scriptPathName;
        Ogre::String scriptName;
        Ogre::String scriptFilePathName;
        Ogre::String scriptContent;
        const Ogre::String name;
        // int scriptReference;
        luabind::object compiledScript;
        luabind::object compiledStateScript;
        // The 'update' function of compiledScript, see callUpdateFunction
        luabind::object updateFunction;
        bool updateFunctionLookedUp;
        bool compiled;
        bool compileError;
        Ogre::String strInterfaceFunctionsTemplate;
        Ogre::String moduleName;
        std::set<Ogre::String> errorMessages;
        bool isGlobal;
    };

}; // namespace end

// Convenience macro: single line at the top of any function that touches
// luabind::object / calls into Lua. Captures the calling function's name
// automatically for the log message. Usage:
//
//     void SomeClass::someMethod(void)
//     {
//         NOWA_ASSERT_LOGIC_THREAD();
//         ... luabind/Lua calls ...
//     }
#define NOWA_ASSERT_LOGIC_THREAD() NOWA::LuaScript::assertLogicThread(__FUNCTION__)

#endif
