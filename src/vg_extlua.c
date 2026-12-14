/* vg_extlua.c
 *
 * soluna extlua entry for soluna-vg.
 *
 * The module is linked together with <soluna>/extlua/extlua.c, which
 * provides local stand-ins for the Lua C API. `luaapi_init` installs them
 * from the function pointer table the engine puts into the lua_State
 * extraspace, so the module does not need the executable to export `lua_*`.
 *
 * Registered as `ext.vg`: `extlua_preload : vg` in a .game, then
 * `require "ext.vg"`.
 */
#include <lua.h>
#include <lauxlib.h>

LUA_API void luaapi_init(lua_State *L);
int luaopen_vg(lua_State *L);

#if defined(_WIN32)
#define EXTLUA_EXPORT __declspec(dllexport)
#else
#define EXTLUA_EXPORT __attribute__((visibility("default")))
#endif

EXTLUA_EXPORT int
extlua_init(lua_State *L) {
	luaapi_init(L);
	luaL_Reg modules[] = {
		{ "ext.vg", luaopen_vg },
		{ NULL, NULL },
	};
	luaL_newlib(L, modules);
	return 1;
}
