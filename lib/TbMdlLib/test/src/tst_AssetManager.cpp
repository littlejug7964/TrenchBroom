/*
 Copyright (C) 2026 Kristian Duske

 This file is part of TrenchBroom.

 TrenchBroom is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 TrenchBroom is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with TrenchBroom. If not, see <http://www.gnu.org/licenses/>.
 */

#include "TestEnvironment.h"
#include "TestLogger.h"
#include "fs/TestEnvironment.h"
#include "gl/ResourceManager.h"
#include "gl/TestGl.h"
#include "gl/TestUtils.h"
#include "mdl/AssetManager.h"
#include "mdl/CatchConfig.h"
#include "mdl/EntityDefinition.h"
#include "mdl/EntityDefinitionManager.h"
#include "mdl/EntityModel.h"
#include "mdl/EntityModelManager.h"
#include "mdl/EnvironmentConfig.h"
#include "mdl/GameConfigFixture.h"
#include "mdl/MaterialManager.h"
#include "mdl/TestUtils.h"

#include "kd/task_manager.h"

#include "vm/bbox.h"
#include "vm/bbox_io.h"

#include <filesystem>

#include <catch2/catch_test_macros.hpp>

namespace tb::mdl
{

TEST_CASE("AssetManager")
{
  const auto imagePath =
    getFixtureRoot()
    / "test/mdl/LoadMaterialCollections/shaders/shader_with_missing_image/fallback/"
      "textures/__TB_empty.png";

  auto env = fs::TestEnvironment{[&](auto& e) {
    e.createDirectory("textures");
    e.createDirectory("mod/textures");
    e.createDirectory("mod/progs");
    std::filesystem::copy_file(imagePath, e.dir() / "textures/game.png");
    std::filesystem::copy_file(imagePath, e.dir() / "mod/textures/mod.png");
    std::filesystem::copy_file(
      getFixtureRoot() / "test/mdl/LoadMdlModel/armor.mdl",
      e.dir() / "mod/progs/armor.mdl");
    std::filesystem::copy_file(
      getFixtureRoot() / "test/mdl/Map/folder/cr8_a_excerpt.wad", e.dir() / "test.wad");
    e.createFile("Test.fgd", R"(@PointClass = item_test : "Test" [])");
  }};

  auto gameInfo = DefaultGameInfo;
  gameInfo.gameConfig.materialConfig.extensions = {".png", ".D"};
  gameInfo.gameConfig.materialConfig.palette = std::filesystem::path{};

  const auto environmentConfig = EnvironmentConfig{};
  auto taskManager = createTestTaskManager();
  auto resourceManager = gl::ResourceManager{};
  auto logger = TestLogger{};

  auto assetManager =
    AssetManager{environmentConfig, gameInfo, *taskManager, resourceManager, logger};

  const auto& definitions = assetManager.entityDefinitionManager();
  const auto& materials = assetManager.materialManager();

  auto gl = gl::TestGl{};
  const auto processContext = gl::ProcessContext{gl, [](auto, auto) {}};

  SECTION("reload")
  {
    const auto config = AssetConfig{
      .gamePath = env.dir(),
      .searchPaths = {"mod"},
      .wadSearchPaths = {env.dir()},
      .wadPaths = {"test.wad"},
      .entityDefinitionFile = EntityDefinitionFileSpec::makeExternal("Test.fgd"),
      .entityDefinitionSearchPaths = {env.dir()},
    };

    assetManager.reload(config);

    SECTION("loads the entity definitions")
    {
      CHECK(definitions.definition("item_test") != nullptr);
    }

    SECTION("loads materials from the game path, the mods and the wads")
    {
      CHECK(materials.material("game") != nullptr);
      CHECK(materials.material("mod") != nullptr);
      CHECK(materials.material("added") != nullptr);
    }

    SECTION("loads entity models from the mods")
    {
      const auto* model = assetManager.entityModelManager().model("progs/armor.mdl");
      REQUIRE(model != nullptr);

      gl::processResourcesSync(resourceManager, processContext);
      CHECK(model->data() != nullptr);
    }

    SECTION("replaces the assets if the config has changed")
    {
      // load the model from the mod so that it is cached
      const auto* oldModel = assetManager.entityModelManager().model("progs/armor.mdl");
      REQUIRE(oldModel != nullptr);

      gl::processResourcesSync(resourceManager, processContext);
      REQUIRE(oldModel->data() != nullptr);

      assetManager.reload(AssetConfig{
        .gamePath = env.dir(),
        .searchPaths = {},
        .wadSearchPaths = {},
        .wadPaths = {},
        .entityDefinitionFile = std::nullopt,
        .entityDefinitionSearchPaths = {},
      });

      CHECK(definitions.definitions().empty());
      CHECK(materials.material("game") != nullptr);
      CHECK(materials.material("mod") == nullptr);
      CHECK(materials.material("added") == nullptr);

      const auto* model = assetManager.entityModelManager().model("progs/armor.mdl");
      REQUIRE(model != nullptr);

      gl::processResourcesSync(resourceManager, processContext);
      CHECK(model->data() == nullptr);
    }

    SECTION("clears the entity definitions if they cannot be loaded")
    {
      auto otherConfig = config;
      otherConfig.entityDefinitionFile =
        EntityDefinitionFileSpec::makeExternal("does_not_exist.fgd");

      const auto errorCount = logger.countMessages(LogLevel::Error);
      assetManager.reload(otherConfig);

      CHECK(definitions.definitions().empty());
      CHECK(logger.countMessages(LogLevel::Error) == errorCount + 1);
    }
  }

  SECTION("adds entity definitions from the game file system")
  {
    env.createDirectory("models");
    env.createFile(
      "models/entity.dat",
      R"(item_test|models/box.md2|1|1|1|general|-8|-8|-8|8|8|8|noshadow|1|0|0|0|0|0|0:0|0|0|none|Test from DAT
ob_eye|models/eye.md2|1|1|1|general|-16|-16|0|16|16|64|noshadow|1|0|0|0|0|0|0:0|0|0|none|Eye from DAT)");

    auto gameInfoWithGameDefinitions = gameInfo;
    gameInfoWithGameDefinitions.gameConfig.entityConfig.gameDefFilePaths = {
      "models/entity.dat",
      "models/does_not_exist.dat",
    };

    auto otherAssetManager = AssetManager{
      environmentConfig,
      gameInfoWithGameDefinitions,
      *taskManager,
      resourceManager,
      logger};

    otherAssetManager.reload(AssetConfig{
      .gamePath = env.dir(),
      .searchPaths = {},
      .wadSearchPaths = {},
      .wadPaths = {},
      .entityDefinitionFile = EntityDefinitionFileSpec::makeExternal("Test.fgd"),
      .entityDefinitionSearchPaths = {env.dir()},
    });

    const auto& otherDefinitions = otherAssetManager.entityDefinitionManager();

    // the definition from the selected file takes precedence
    const auto* testDefinition = otherDefinitions.definition("item_test");
    REQUIRE(testDefinition != nullptr);
    CHECK(testDefinition->description == "Test");

    const auto* eyeDefinition = otherDefinitions.definition("ob_eye");
    REQUIRE(eyeDefinition != nullptr);
    CHECK(eyeDefinition->description == "Eye from DAT");
    REQUIRE(eyeDefinition->pointEntityDefinition);
    CHECK(
      eyeDefinition->pointEntityDefinition->bounds
      == vm::bbox3d{{-16, -16, 0}, {16, 16, 64}});
  }
}

} // namespace tb::mdl
