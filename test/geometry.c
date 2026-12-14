#include <stdio.h>

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>

int luaopen_vg(lua_State *L);

int
main(void) {
	lua_State *L = luaL_newstate();
	if (L == NULL)
		return 1;
	luaL_openlibs(L);
	luaL_requiref(L, "ext.vg", luaopen_vg, 0);
	int failed = luaL_dofile(L, "test/geometry.lua") != LUA_OK;
	if (failed)
		fprintf(stderr, "%s\n", lua_tostring(L, -1));
	lua_close(L);
	return failed;
}
