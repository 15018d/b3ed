// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// JSON-кодек, сохранение типов в задачах/IPC и восстановление после неверных данных.
#include <doctest/doctest.h>
#include <chrono>
#include <fstream>
#include <thread>
#include "plugins/runtime.hpp"
#include "plugins/effects.hpp"
#include "plugins/service.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
using namespace b3ed::plugins;
using namespace std::chrono_literals;
namespace {
constexpr auto kManifest = R"({"api_version":1,"id":"json","name":"JSON","entry":"main.lua","commands":[{"name":"test","title":"Test"}]})";
json::Value context() {
    json::Object value; value.set("buffer", 1); value.set("version", 0); value.set("text", "source");
    return value;
}
json::Value request(std::string method, json::Value args = json::Object{}) {
    json::Object value; value.set("method", std::move(method)); value.set("name", "test");
    value.set("context", context()); value.set("args", std::move(args)); return value;
}
struct VM {
    test::TempDir dir;
    std::unique_ptr<Runtime> runtime;
    explicit VM(std::string_view body) {
        std::ofstream(dir.path() / "main.lua") << "local j=b3ed.json\n" << body;
        auto manifest = parse_manifest(kManifest); REQUIRE(manifest); manifest->root = dir.path();
        runtime = std::make_unique<Runtime>(std::move(*manifest));
        const auto result = runtime->call(request("activate"));
        REQUIRE_MESSAGE(result.find("ok")->as_bool() == true, json::write(result));
    }
    json::Value call(json::Value args = json::Object{}) { return runtime->call(request("command", std::move(args))); }
    void check() {
        const auto result = call(); CHECK_MESSAGE(result.find("ok")->as_bool() == true, json::write(result));
    }
    void finish_task() {
        const auto result = call(); const auto plan = plan_effects(result, "source"); REQUIRE_MESSAGE(plan, json::write(result));
        REQUIRE(plan->tasks.size() == 1);
        json::Object step; step.set("method", "task_step"); step.set("token", plan->tasks.front().token);
        for (int i = 0; i < 4096; ++i) {
            const auto update = runtime->call(step);
            REQUIRE_MESSAGE(update.find("ok")->as_bool() == true, json::write(update));
            if (!update.find("task_pending")) {
                const auto effects = plan_effects(update, "source"); REQUIRE(effects); CHECK(effects->status == "complete"); return;
            }
        }
        FAIL("JSON task did not complete");
    }
};
}

TEST_CASE("plugin JSON: scalar values, UTF-8, NUL and int64 preserve their values") {
    VM vm(R"(
b3ed.register_command('test',function()
    assert(j.null==b3ed.null and j.decode('null')==j.null)
    assert(j.type(j.null)=='null' and j.type(nil)=='null' and j.type(false)=='boolean')
    assert(j.type(42)=='number' and j.type('x')=='string' and j.type(j.encode)==nil)
    assert(j.encode(nil)=='null' and j.encode(false)=='false' and j.decode('false')==false)
    for _,text in ipairs({'9223372036854775807','-9223372036854775808','42'}) do
        local value=j.decode(text);assert(math.type(value)=='integer' and j.encode(value)==text)
    end
    assert(j.decode('1.25')==1.25)
    local value='Привет é🙂\0\n\t';assert(j.decode(j.encode(value))==value)
    assert(j.decode([["\uD83D\uDE42"]])=='🙂')
end)
)"); vm.check();
}

TEST_CASE("plugin JSON: empty arrays and objects retain their types after mutation") {
    VM vm(R"(
b3ed.register_command('test',function()
    assert(j.encode({})=='{}' and j.encode(j.array())=='[]' and j.encode(j.object())=='{}')
    assert(j.type({})=='object' and j.type({1})=='array')
    assert(j.type(j.array())=='array' and j.type(j.object())=='object')
    assert(j.encode(j.array(nil))=='[]' and j.encode(j.array({}))=='[]')
    local value=j.decode('[[],{},null,[1]]');table.remove(value[4],1)
    assert(j.encode(value)=='[[],{},null,[]]')
    assert(j.type(value[1])=='array' and j.type(value[2])=='object' and j.type(value[4])=='array')
    value[4].bad=true;assert(not pcall(j.encode,value));value[4].bad=nil
    value[2][1]=1;assert(not pcall(j.encode,value));value[2][1]=nil
    assert(j.encode(value)=='[[],{},null,[]]')
    local alias={};assert(j.encode({alias,alias})=='[{},{}]')
end)
)"); vm.check();
}

TEST_CASE("plugin JSON: constructors preserve identity and metatables and reject changes atomically") {
    VM vm(R"(
b3ed.register_command('test',function()
    local mt={__metatable='kept',__len=function() return 9000 end,__index=function() error('must not run') end}
    local value=setmetatable({},mt)
    assert(j.array(value)==value and getmetatable(value)=='kept' and j.encode(value)=='[]')
    assert(j.object(value)==value and getmetatable(value)=='kept' and j.encode(value)=='{}')
    value[1]=true;assert(not pcall(j.object,value));assert(j.array(value)==value)
    value.bad=true;assert(not pcall(j.object,value));value.bad=nil;value[1]=nil
    assert(j.encode(value)=='[]')
    for _,item in ipairs({false,1,'text',function() end}) do
        assert(not pcall(j.array,item) and not pcall(j.object,item))
    end
end)
)"); vm.check();
}

TEST_CASE("plugin JSON: strict syntax and invalid values remain recoverable Lua errors") {
    VM vm(R"(
b3ed.register_command('test',function()
    for _,text in ipairs({'','[1,]','/*comment*/null','NaN','Infinity','01','{} true',
        '{"same":1,"same":2}',[[{"same":1,"\u0073ame":2}]],[["\uD800"]],[["\uDC00"]],string.char(255)}) do
        assert(not pcall(j.decode,text),text)
    end
    local cyclic={};cyclic.self=cyclic
    for _,value in ipairs({function() end,0/0,math.huge,cyclic,{[2]=1},{1,bad=2},string.char(255)}) do
        assert(not pcall(j.encode,value))
    end
    local ok,error=pcall(j.decode,'[\n?]');assert(not ok and error:find('2:1',1,true))
    assert(j.encode(j.decode('[[],null,true]'))=='[[],null,true]')
end)
)"); vm.check(); vm.check();
}

TEST_CASE("plugin JSON: byte, key, depth and node limits apply before Lua publication") {
    VM vm(R"(
b3ed.register_command('test',function()
    local limit=1048576
    local text='"'..string.rep('x',limit-2)..'"';assert(j.encode(j.decode(text))==text)
    assert(not pcall(j.decode,text..' ') and not pcall(j.encode,string.rep('x',limit)))
    assert(not pcall(j.encode,string.rep('\0',math.floor(limit/6)+1)))
    local key=string.rep('é',128);local good='{"'..key..'":0}'
    assert(j.decode(good)[key]==0 and not pcall(j.decode,'{"'..key..'x":0}'))
    assert(not pcall(j.encode,{[key..'x']=0}))
    local nodes='['..string.rep('0,',4094)..'0]';assert(j.encode(j.decode(nodes))==nodes)
    assert(not pcall(j.decode,'['..string.rep('0,',4095)..'0]'))
    local deep=string.rep('[',16)..'0'..string.rep(']',16)
    assert(j.encode(j.decode(deep))==deep and not pcall(j.decode,'['..deep..']'))
    local empty=string.rep('[',17)..string.rep(']',17);assert(j.encode(j.decode(empty))==empty)
    assert(not pcall(j.decode,'['..empty..']'))
end)
)"); vm.check();
}

TEST_CASE("plugin JSON: type annotations do not retain discarded tables in the Lua heap") {
    VM vm(R"(
b3ed.register_command('test',function()
    b3ed.start_task({id='collect'},function()
        for i=1,24000 do
            j.array({string.rep('x',1024)..tostring(i)})
            if i%50==0 then b3ed.task_yield() end
        end
        return j.decode('[[],{},null]')
    end,function(_,answer)
        assert(answer.ok and j.encode(answer.value)=='[[],{},null]');b3ed.status('complete')
    end)
end)
)"); vm.finish_task();
}

TEST_CASE("plugin JSON: typed arguments and task results survive the real host protocol") {
    test::TempDir dir; const auto root = dir.path() / "json"; std::filesystem::create_directory(root);
    std::ofstream(root / "plugin.json") << kManifest;
    std::ofstream(root / "main.lua") << R"(
local j=b3ed.json
b3ed.register_command('test',function(_,args)
    assert(j.encode(args.values)=='[[],{},null]')
    b3ed.start_task({id='json'},function() b3ed.task_yield();return j.decode('[[],{},null]') end,
        function(_,answer) assert(answer.ok);b3ed.run_command('test.consume',{values=answer.value}) end)
end)
)";
    Service service([] {}); service.reload(dir.path(), {});
    const auto wait = [&](const auto& predicate) {
        const auto deadline = std::chrono::steady_clock::now() + 8s;
        while (std::chrono::steady_clock::now() < deadline) {
            for (const auto& update : service.take()) {
                REQUIRE_FALSE(update.stopped);
                if (predicate(update)) return true;
            }
            std::this_thread::sleep_for(5ms);
        }
        return false;
    };
    REQUIRE(wait([](const auto& update) { return update.catalog != nullptr; }));
    Context captured; captured.metadata = context();
    const auto args = json::parse(R"({"values":[[],{},null]})"); REQUIRE(args);
    REQUIRE(service.command("json", "test", captured, *args));
    REQUIRE(wait([](const auto& update) {
        const auto effects = plan_effects(update.result, "source");
        if (!effects || effects->commands.empty()) return false;
        const auto* value = effects->commands.front().args.find("values"); REQUIRE(value);
        CHECK(json::write(*value, {.indent = 0}) == "[[],{},null]"); return true;
    }));
}
