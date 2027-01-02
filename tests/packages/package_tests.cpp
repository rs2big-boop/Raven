#include <gtest/gtest.h>
#include "raven/packages/lockfile.hpp"
#include "raven/platform/filesystem.hpp"
#include "raven/packages/dependency_resolver.hpp"
#include "raven/packages/package_manager.hpp"
#include <filesystem>

namespace fs = std::filesystem;
using namespace raven::packages;

TEST(PackageTest, LockfileReadWriteRoundtrip) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto test_path = (temp.path() / "test_raven.lock").string();
    std::vector<LockedPackage> original = {
        {"math-lib", "1.2.0", "github.com/raven/math-lib", "sha256:abc123"},
        {"net-http", "0.5.1", "github.com/raven/net-http", "sha256:def456"}
    };

    bool ok = Lockfile::write(test_path, original);
    EXPECT_TRUE(ok);
    EXPECT_TRUE(Lockfile::exists(test_path));

    auto parsed = Lockfile::read(test_path);
    ASSERT_EQ(parsed.size(), 2u);
    EXPECT_EQ(parsed[0].name, "math-lib");
    EXPECT_EQ(parsed[0].version, "1.2.0");
    EXPECT_EQ(parsed[0].source, "github.com/raven/math-lib");
    EXPECT_EQ(parsed[0].hash, "sha256:abc123");

    EXPECT_EQ(parsed[1].name, "net-http");
    EXPECT_EQ(parsed[1].version, "0.5.1");

}

TEST(PackageTest, DependencyResolverLinear) {
    DependencyResolver resolver;
    resolver.add_package({"A", ">=1.0", {"B"}});
    resolver.add_package({"B", ">=1.0", {"C"}});
    resolver.add_package({"C", ">=1.0", {}});

    std::vector<std::string> order;
    std::string err;
    bool ok = resolver.resolve(order, err);
    EXPECT_TRUE(ok);
    EXPECT_TRUE(err.empty());
    ASSERT_EQ(order.size(), 3u);
    EXPECT_EQ(order[0], "C");
    EXPECT_EQ(order[1], "B");
    EXPECT_EQ(order[2], "A");
}

TEST(PackageTest, DependencyResolverCircularDetection) {
    DependencyResolver resolver;
    resolver.add_package({"pkg1", "1.0", {"pkg2"}});
    resolver.add_package({"pkg2", "1.0", {"pkg1"}});

    std::vector<std::string> order;
    std::string err;
    bool ok = resolver.resolve(order, err);
    EXPECT_FALSE(ok);
    EXPECT_FALSE(err.empty());
    EXPECT_NE(err.find("Circular dependency"), std::string::npos);
}

TEST(PackageTest, PackageManagerInitManifest) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto manifest = (temp.path() / "raven.json").string();

    bool ok = PackageManager::init_manifest("test_app", manifest);
    EXPECT_TRUE(ok);
    EXPECT_TRUE(fs::exists(manifest));

    // Second init should fail because file exists
    EXPECT_FALSE(PackageManager::init_manifest("test_app", manifest));

}

TEST(PackageTest, PackageManagerSearchRegistry) {
    auto all_pkgs = PackageManager::search_registry("");
    EXPECT_GE(all_pkgs.size(), 5u);

    auto router_pkg = PackageManager::search_registry("router");
    ASSERT_FALSE(router_pkg.empty());
    EXPECT_EQ(router_pkg[0].name, "raven-router");

    auto redis_pkg = PackageManager::search_registry("redis");
    ASSERT_FALSE(redis_pkg.empty());
    EXPECT_EQ(redis_pkg[0].name, "raven-redis");
}

TEST(PackageTest, PackageManagerAddDependencyAndPublish) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto manifest = (temp.path() / "raven.json").string();

    EXPECT_TRUE(PackageManager::init_manifest("demo_pkg", manifest));
    EXPECT_TRUE(PackageManager::add_dependency("raven-jwt", "0.9.4", manifest));

    std::string pub_msg;
    EXPECT_TRUE(PackageManager::publish_package(manifest, pub_msg));
    EXPECT_NE(pub_msg.find("successfully validated"), std::string::npos);

}

#include "raven/runtime/json_codec.hpp"
#include <fstream>
#include <algorithm>
#include <random>
#include <sstream>
namespace {
std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
void put(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary);
    out << bytes;
}
}

TEST(PackageTest, DependencyOrderingDeterministicAndFailureAtomic) {
    const std::vector<Dependency> graph{
        {"a","1",{"b","z","b"}},{"b","1",{"x"}},{"c","1",{"x","a"}},
        {"d","1",{}},{"z","1",{"x"}}
    };
    std::vector<Dependency> shuffled=graph;
    std::mt19937 rng(319);
    std::vector<std::string> order;
    std::string err;
    for(int i=0;i<100;++i){
        std::shuffle(shuffled.begin(),shuffled.end(),rng);
        DependencyResolver r;
        for(auto d:shuffled){std::shuffle(d.dependencies.begin(),d.dependencies.end(),rng);r.add_package(d);}
        ASSERT_TRUE(r.resolve(order,err)) << err;
        EXPECT_EQ(order,(std::vector<std::string>{"x","b","z","a","c","d"}));
    }
    DependencyResolver r;
    r.add_package({"a","1",{}});
    r.add_package({"z","1",{"z"}});
    EXPECT_FALSE(r.resolve(order,err));
    EXPECT_TRUE(order.empty());
    EXPECT_NE(err.find("z"),std::string::npos);
    r.add_package({"z","1",{}});
    EXPECT_TRUE(r.resolve(order,err));
    EXPECT_TRUE(err.empty());
    EXPECT_EQ(order,(std::vector<std::string>{"a","z"}));
}

TEST(PackageTest, DependencyResolverDeepChainDoesNotUseNativeStack) {
    constexpr int count=100000;
    DependencyResolver r;
    for(int i=count-1;i>=0;--i){
        auto name="node-"+std::to_string(1000000+i);
        auto next="node-"+std::to_string(1000000+i+1);
        r.add_package({name,"1",i+1<count?std::vector<std::string>{next}:std::vector<std::string>{}});
    }
    std::vector<std::string> order;
    std::string err;
    ASSERT_TRUE(r.resolve(order,err)) << err;
    ASSERT_EQ(order.size(),static_cast<std::size_t>(count));
    for(int i=0;i<count;++i) ASSERT_EQ(order[i],"node-"+std::to_string(1000000+count-1-i));
    r.add_package({"node-1099999","1",{"node-1000000"}});
    EXPECT_FALSE(r.resolve(order,err));
    EXPECT_TRUE(order.empty());
    EXPECT_FALSE(err.empty());
}

TEST(PackageTest, ManifestEditsUseParsedJsonAndPreserveOtherFields) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto path=temp.path()/"raven.json";
    const auto file=path.string();
    put(path,R"({"name":"demo","version":"1.0","description":"a brace } and \"dependencies\"","other":{"dependencies":{"keep":true},"list":[1,null]},"dependencies":{"a":"1","b":"2","c":"3"}})");
    auto original=raven::json::decode(slurp(path)).as_map();
    ASSERT_TRUE(PackageManager::add_dependency("b","new\"version",file));
    ASSERT_TRUE(PackageManager::add_dependency("a}","4",file));
    ASSERT_TRUE(PackageManager::remove_dependency("a",file));
    ASSERT_TRUE(PackageManager::remove_dependency("c",file));
    auto edited=raven::json::decode(slurp(path)).as_map();
    EXPECT_EQ(edited->at("description").as_string(),original->at("description").as_string());
    EXPECT_TRUE(edited->at("other") == original->at("other"));
    auto deps=edited->at("dependencies").as_map();
    ASSERT_EQ(deps->size(),2u);
    EXPECT_EQ(deps->at("b").as_string(),"new\"version");
    EXPECT_EQ(deps->at("a}").as_string(),"4");
    const auto unchanged=slurp(path);
    EXPECT_TRUE(PackageManager::add_dependency("b","new\"version",file));
    EXPECT_FALSE(PackageManager::remove_dependency("missing",file));
    EXPECT_EQ(slurp(path),unchanged);
    EXPECT_TRUE(PackageManager::remove_dependency("b",file));
    EXPECT_TRUE(PackageManager::remove_dependency("a}",file));
    EXPECT_TRUE(raven::json::decode(slurp(path)).as_map()->at("dependencies").as_map()->empty());
}

TEST(PackageTest, ManifestInvalidAndExistingFilesRemainUntouched) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto path=temp.path()/"raven.json";
    const auto file=path.string();
    ASSERT_TRUE(PackageManager::init_manifest("name\" with \\ and newline\n",file));
    EXPECT_EQ(raven::json::decode(slurp(path)).as_map()->at("name").as_string(),"name\" with \\ and newline\n");
    const auto original=slurp(path);
    EXPECT_FALSE(PackageManager::init_manifest("another",file));
    EXPECT_EQ(slurp(path),original);
    std::string msg;
    EXPECT_TRUE(PackageManager::publish_package(file,msg));
    EXPECT_NE(msg.find("no registry publication"),std::string::npos);
    for(const std::string invalid:{"{","[]",R"({"name":"x","version":"1","dependencies":false})",
                                  R"({"name":"x","version":"1","dependencies":{"a":3}})"}){
        put(path,invalid);
        EXPECT_FALSE(PackageManager::add_dependency("a","2",file));
        EXPECT_FALSE(PackageManager::remove_dependency("a",file));
        EXPECT_FALSE(PackageManager::publish_package(file,msg));
        EXPECT_EQ(slurp(path),invalid);
    }
    put(path,R"({"name":1,"version":"1","dependencies":{}})");
    EXPECT_FALSE(PackageManager::publish_package(file,msg));
    fs::remove(path);
    EXPECT_TRUE(PackageManager::add_dependency("first","1.0",file));
    EXPECT_EQ(raven::json::decode(slurp(path)).as_map()->at("dependencies").as_map()->at("first").as_string(),"1.0");
    EXPECT_FALSE(PackageManager::init_manifest("x",(temp.path()/"missing"/"raven.json").string()));
}

TEST(PackageTest, LockfileCheckedDeterministicAndRejectsMalformedRecords) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto file=temp.path()/"raven.lock";
    std::vector<LockedPackage> packages{{"z","v1","local path","git:abc"},{"a","v2","local other","git:def"}};
    ASSERT_TRUE(Lockfile::write(file.string(),packages));
    const auto expected=slurp(file);
    std::reverse(packages.begin(),packages.end());
    ASSERT_TRUE(Lockfile::write(file.string(),packages));
    EXPECT_EQ(slurp(file),expected);
    std::string crlf;
    for(char c:expected){if(c=='\n')crlf+='\r';crlf+=c;}
    put(file,crlf);
    ASSERT_TRUE(Lockfile::read_checked(file.string(),packages));
    ASSERT_EQ(packages.size(),2u);
    EXPECT_EQ(packages[0].name,"a");
    EXPECT_EQ(packages[1].source,"local path");
    const auto unchanged=slurp(file);
    packages[0].source="bad\nline";
    EXPECT_FALSE(Lockfile::write(file.string(),packages));
    EXPECT_EQ(slurp(file),unchanged);
    for(const std::string malformed:{"package a\n  version: v1\n",
          "package a\n  version: v1\n  source: one\n  source: two\n",
          "package a\n  version: v1\n  source: s\npackage a\n  version: v2\n  source: s\n"}){
        put(file,malformed);
        EXPECT_FALSE(Lockfile::read_checked(file.string(),packages));
        EXPECT_TRUE(packages.empty());
        EXPECT_EQ(slurp(file),malformed);
    }
}

TEST(PackageTest, ProjectLockProtectsManifestWithoutRemovingExistingGuard) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto path=temp.path()/"raven.json",guard=temp.path()/".raven-package-lock";
    ASSERT_TRUE(PackageManager::init_manifest("example",path.string()));
    const auto original=slurp(path);
    ASSERT_TRUE(fs::create_directory(guard));
    EXPECT_FALSE(PackageManager::add_dependency("a","1",path.string()));
    EXPECT_FALSE(PackageManager::remove_dependency("a",path.string()));
    EXPECT_FALSE(PackageManager::init_manifest("other",(temp.path()/"other.json").string()));
    EXPECT_EQ(slurp(path),original);
    EXPECT_TRUE(fs::is_directory(guard));
    ASSERT_TRUE(fs::remove(guard));
    EXPECT_TRUE(PackageManager::add_dependency("a","1",path.string()));
    EXPECT_FALSE(fs::exists(guard));
}

TEST(PackageTest, ProjectScaffoldDoesNotOverwriteAndEscapesManifestName){
    raven::platform::TemporaryDirectory temp;ASSERT_FALSE(temp.path().empty());
    const auto root=temp.path()/"project with spaces";
    ASSERT_TRUE(PackageManager::init_project(root.string(),"A \"quoted\" project"));
    auto manifest=root/"raven.json",source=root/"src/main.rvn",test=root/"tests/main_test.rvn";
    auto contents=[](const fs::path& p){std::ifstream file(p,std::ios::binary);return std::string(std::istreambuf_iterator<char>(file),{});};
    const auto initial=contents(manifest),main=contents(source),starter=contents(test);
    const auto parsed=raven::json::decode(initial);ASSERT_TRUE(parsed.is_map());EXPECT_EQ(parsed.as_map()->at("name").as_string(),"A \"quoted\" project");
    EXPECT_FALSE(PackageManager::init_project(root.string(),"another"));EXPECT_EQ(contents(manifest),initial);EXPECT_EQ(contents(source),main);EXPECT_EQ(contents(test),starter);
    const auto existing=temp.path()/"existing";fs::create_directories(existing/"src");std::ofstream(existing/"src/main.rvn")<<"preserve";
    EXPECT_FALSE(PackageManager::init_project(existing.string(),"other"));EXPECT_FALSE(fs::exists(existing/"raven.json"));EXPECT_FALSE(fs::exists(existing/"tests"));EXPECT_EQ(contents(existing/"src/main.rvn"),"preserve");
    const auto custom=temp.path()/"custom";fs::create_directories(custom/"tests");std::ofstream(custom/".gitignore")<<"custom";std::ofstream(custom/"tests/main_test.rvn")<<"existing";
    ASSERT_TRUE(PackageManager::init_project(custom.string(),"custom"));EXPECT_EQ(contents(custom/".gitignore"),"custom");EXPECT_EQ(contents(custom/"tests/main_test.rvn"),"existing");
}
