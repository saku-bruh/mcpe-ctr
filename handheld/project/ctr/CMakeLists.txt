cmake_minimum_required(VERSION 3.16...4.0)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    if(DEFINED ENV{DEVKITPRO})
        set(CMAKE_TOOLCHAIN_FILE "$ENV{DEVKITPRO}/cmake/3DS.cmake" CACHE PATH "toolchain file")
    else()
        message(FATAL_ERROR "Please define DEVKITPRO to point to your SDK path!")
    endif()
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_COLOR_DIAGNOSTICS ON)

project(minecraftcpp)
enable_language(ASM)

set(CTR_APP_NAME "Minecraft PE")
set(CTR_APP_AUTHOR "Your Team")
set(CTR_APP_DESC "Minecraft PE Port for 3DS")
set(CTR_APP_ICON ${CMAKE_CURRENT_LIST_DIR}/icon.png)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -std=gnu++11 -Wall -fno-rtti")

set(HANDHELD "${CMAKE_CURRENT_LIST_DIR}/../../src")
set(ASSETS_DIR "${CMAKE_CURRENT_LIST_DIR}/../../data")

add_definitions(-D__3DS__)

if(DEMO)
    set(CTR_APP_NAME "Minecraft PE Demo")
    add_definitions(-DDEMO_MODE)
endif()

add_compile_options(-O2 -flto -ffast-math -fomit-frame-pointer -fpermissive -fno-exceptions)

if(PUBLISH)
    add_definitions(-DPUBLISH)
endif()

# Core-1 limit as ONE build option driving BOTH the RSF MaxCpu exheader
# cap and the worker's APT_SetAppCpuTimeLimit request, so the two can never
# disagree. Packed MaxCpu = percent | 0x80 (bit7 mode): 30 -> 0x9E, 50 -> 0xB2.
# Old 2DS hung at both 80% and 50%. Keep the worker at 30%.
set(MCPE_CORE1_PERCENT "30" CACHE STRING "Core-1 cpu-time limit percent")
if(NOT MCPE_CORE1_PERCENT MATCHES "^[0-9]+$" OR MCPE_CORE1_PERCENT LESS 1 OR MCPE_CORE1_PERCENT GREATER 100)
    message(FATAL_ERROR "MCPE_CORE1_PERCENT must be an integer in 1..100 (got '${MCPE_CORE1_PERCENT}')")
endif()
math(EXPR MCPE_MAX_CPU "${MCPE_CORE1_PERCENT} + 128" OUTPUT_FORMAT HEXADECIMAL)
set(MCPE_MAX_CPU "${MCPE_MAX_CPU}" CACHE STRING "RSF MaxCpu value (packed core-1 percent+mode), derived from MCPE_CORE1_PERCENT" FORCE)
option(MCPE_DEBUG_LOGS "Write 3DS diagnostic logs and test dumps to SD" OFF)
if(MCPE_DEBUG_LOGS)
    add_definitions(-DMCPE_DEBUG_LOGS=1)
endif()

option(MCPE_TEST_HOME_CLOSE "Test-only: SELECT alone forces the HOME-close exit path" OFF)
if(MCPE_TEST_HOME_CLOSE)
    add_definitions(-DMCPE_TEST_HOME_CLOSE=1)
endif()
# MCPE_SECOND_CORE: mesh-building worker thread on core 1 (APT
# cpu-time limit; falls back to the main-thread path when core 1 is
# unavailable). ON by default (permanent shipped configuration);
# OFF is a diagnostics-only override.
option(MCPE_SECOND_CORE "Enable experimental second-core mesh worker" ON)
if(MCPE_SECOND_CORE)
    add_definitions(-DMCPE_SECOND_CORE=1)
    add_definitions(-DMCPE_CORE1_PERCENT=${MCPE_CORE1_PERCENT})
endif()
option(MCPE_TEST_APT_CASCADE "Test-only: try APT 80/50/30 cascade (user builds request the configured limit)" OFF)
if(MCPE_TEST_APT_CASCADE)
    add_definitions(-DMCPE_TEST_APT_CASCADE=1)
endif()
option(MCPE_TEST_WORKER_STALE "Test-only: force every worker job stale (requeue path)" OFF)
if(MCPE_TEST_WORKER_STALE)
    add_definitions(-DMCPE_TEST_WORKER_STALE=1)
endif()
option(MCPE_TEST_WORKER_OVERFLOW "Test-only: first worker job uses a 1-vertex cap (overflow path)" OFF)
if(MCPE_TEST_WORKER_OVERFLOW)
    add_definitions(-DMCPE_TEST_WORKER_OVERFLOW=1)
endif()
option(MCPE_SECOND_CORE_HASH "Worker-vs-main mesh hash comparison (test builds)" OFF)
if(MCPE_SECOND_CORE_HASH)
    add_definitions(-DMCPE_SECOND_CORE_HASH=1)
endif()

# === RAKNET LIBRARY ===
add_library(raknet
        ${HANDHELD}/raknet/DS_Table.cpp
        ${HANDHELD}/raknet/FormatString.cpp
        ${HANDHELD}/raknet/EncodeClassName.cpp
        ${HANDHELD}/raknet/SuperFastHash.cpp
        ${HANDHELD}/raknet/RakPeer.cpp
        ${HANDHELD}/raknet/DS_BytePool.cpp
        ${HANDHELD}/raknet/DS_ByteQueue.cpp
        ${HANDHELD}/raknet/ReliabilityLayer.cpp
        ${HANDHELD}/raknet/RakNetTransport2.cpp
        ${HANDHELD}/raknet/CheckSum.cpp
        ${HANDHELD}/raknet/TCPInterface.cpp
        ${HANDHELD}/raknet/rdlmalloc.cpp
        ${HANDHELD}/raknet/LocklessTypes.cpp
        ${HANDHELD}/raknet/Itoa.cpp
        ${HANDHELD}/raknet/StringCompressor.cpp
        ${HANDHELD}/raknet/BitStream.cpp
        ${HANDHELD}/raknet/GetTime.cpp
        ${HANDHELD}/raknet/WSAStartupSingleton.cpp
        ${HANDHELD}/raknet/StringTable.cpp
        ${HANDHELD}/raknet/RakString.cpp
        ${HANDHELD}/raknet/RakSleep.cpp
        ${HANDHELD}/raknet/DataCompressor.cpp
        ${HANDHELD}/raknet/CCRakNetSlidingWindow.cpp
        ${HANDHELD}/raknet/SignaledEvent.cpp
        ${HANDHELD}/raknet/SHA1.cpp
        ${HANDHELD}/raknet/PacketizedTCP.cpp
        ${HANDHELD}/raknet/RakNetTypes.cpp
        ${HANDHELD}/raknet/RakNetSocket.cpp
        ${HANDHELD}/raknet/PluginInterface2.cpp
        ${HANDHELD}/raknet/Rand.cpp
        ${HANDHELD}/raknet/RakWString.cpp
        ${HANDHELD}/raknet/SimpleMutex.cpp
        ${HANDHELD}/raknet/SocketLayer.cpp
        ${HANDHELD}/raknet/DS_HuffmanEncodingTree.cpp
        ${HANDHELD}/raknet/RakThread.cpp
        ${HANDHELD}/raknet/LinuxStrings.cpp
        ${HANDHELD}/raknet/RakMemoryOverride.cpp
        ${HANDHELD}/raknet/HTTPConnection.cpp
)

target_compile_definitions(raknet PRIVATE
        _RAKNET_SUPPORT_ConnectionGraph2=0
        _RAKNET_SUPPORT_DirectoryDeltaTransfer=0
        _RAKNET_SUPPORT_FileListTransfer=0
        _RAKNET_SUPPORT_FullyConnectedMesh2=0
        _RAKNET_SUPPORT_MessageFilter=0
        _RAKNET_SUPPORT_NatPunchthroughClient=0
        _RAKNET_SUPPORT_NatPunchthroughServer=0
        _RAKNET_SUPPORT_NatTypeDetectionClient=0
        _RAKNET_SUPPORT_NatTypeDetectionServer=0
        _RAKNET_SUPPORT_PacketLogger=0
        _RAKNET_SUPPORT_ReadyEvent=0
        _RAKNET_SUPPORT_ReplicaManager3=0
        _RAKNET_SUPPORT_Router2=0
        _RAKNET_SUPPORT_RPC4Plugin=0
        _RAKNET_SUPPORT_TeamBalancer=0
        _RAKNET_SUPPORT_UDPProxyClient=0
        _RAKNET_SUPPORT_UDPProxyCoordinator=0
        _RAKNET_SUPPORT_UDPProxyServer=0
        _RAKNET_SUPPORT_ConsoleServer=0
        _RAKNET_SUPPORT_RakNetTransport=0
        _RAKNET_SUPPORT_TelnetTransport=0
        _RAKNET_SUPPORT_TCPInterface=0
        _RAKNET_SUPPORT_LogCommandParser=0
        _RAKNET_SUPPORT_RakNetCommandParser=0
        _RAKNET_SUPPORT_EmailSender=0
        _RAKNET_SUPPORT_PacketizedTCP=0
        _RAKNET_SUPPORT_TwoWayAuthentication=0
)

set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wno-reorder -Wno-char-subscripts")

# === MINECRAFT EXECUTABLE ===
option(MCPE_CIRCLE_PAD_PRO "Enable Circle Pad Pro via ir:USER" OFF)
if(MCPE_CIRCLE_PAD_PRO)
    add_definitions(-DMCPE_CIRCLE_PAD_PRO=1)
    set(CPP_INPUT_SOURCES ${HANDHELD}/platform/input/CppInput.cpp ${HANDHELD}/platform/input/iruser.c)
endif()

add_executable(${PROJECT_NAME}
        ${HANDHELD}/main.cpp
        ${HANDHELD}/SharedConstants.cpp
        ${HANDHELD}/nbt/Tag.cpp
        ${HANDHELD}/network/ClientSideNetworkHandler.cpp
        ${HANDHELD}/network/Packet.cpp
        ${HANDHELD}/network/command/CommandServer.cpp
        ${HANDHELD}/network/RakNetInstance.cpp
        ${HANDHELD}/network/PHPDirectoryServer2.cpp
        ${HANDHELD}/network/NetEventCallback.cpp
        ${HANDHELD}/network/NATPunchHandler.cpp
        ${HANDHELD}/network/ServerSideNetworkHandler.cpp

        ${HANDHELD}/platform/CThread.cpp
        ${HANDHELD}/platform/input/Keyboard.cpp
        ${HANDHELD}/platform/input/Mouse.cpp
        ${HANDHELD}/platform/input/Multitouch.cpp
        ${HANDHELD}/platform/input/Controller.cpp
        ${CPP_INPUT_SOURCES}
        ${HANDHELD}/platform/time.cpp
        ${HANDHELD}/world/food/SimpleFoodData.cpp
        ${HANDHELD}/world/phys/HitResult.cpp
        ${HANDHELD}/world/inventory/ContainerMenu.cpp
        ${HANDHELD}/world/inventory/FurnaceMenu.cpp
        ${HANDHELD}/world/inventory/BaseContainerMenu.cpp
        ${HANDHELD}/world/inventory/FillingContainer.cpp
        ${HANDHELD}/world/level/pathfinder/Path.cpp
        ${HANDHELD}/world/level/LightUpdate.cpp
        ${HANDHELD}/world/level/levelgen/RandomLevelSource.cpp
        ${HANDHELD}/world/level/levelgen/CanyonFeature.cpp
        ${HANDHELD}/world/level/levelgen/DungeonFeature.cpp
        ${HANDHELD}/world/level/levelgen/feature/Feature.cpp
        ${HANDHELD}/world/level/levelgen/LargeCaveFeature.cpp
        ${HANDHELD}/world/level/levelgen/LargeFeature.cpp
        ${HANDHELD}/world/level/levelgen/synth/Synth.cpp
        ${HANDHELD}/world/level/levelgen/synth/ImprovedNoise.cpp
        ${HANDHELD}/world/level/levelgen/synth/PerlinNoise.cpp
        ${HANDHELD}/world/level/TickNextTickData.cpp
        ${HANDHELD}/world/level/Explosion.cpp
        ${HANDHELD}/world/level/material/Material.cpp
        ${HANDHELD}/world/level/Level.cpp
        ${HANDHELD}/world/level/chunk/LevelChunk.cpp
        ${HANDHELD}/world/level/MobSpawner.cpp
        ${HANDHELD}/world/level/storage/LevelStorageSource.cpp
        ${HANDHELD}/world/level/storage/ExternalFileLevelStorage.cpp
        ${HANDHELD}/world/level/storage/LevelData.cpp
        ${HANDHELD}/world/level/storage/FolderMethods.cpp
        ${HANDHELD}/world/level/storage/ExternalFileLevelStorageSource.cpp
        ${HANDHELD}/world/level/storage/RegionFile.cpp
        ${HANDHELD}/world/level/LightLayer.cpp
        ${HANDHELD}/world/level/tile/StairTile.cpp
        ${HANDHELD}/world/level/tile/FurnaceTile.cpp
        ${HANDHELD}/world/level/tile/DoorTile.cpp
        ${HANDHELD}/world/level/tile/TallGrass.cpp
        ${HANDHELD}/world/level/tile/HeavyTile.cpp
        ${HANDHELD}/world/level/tile/NetherReactor.cpp
        ${HANDHELD}/world/level/tile/StoneSlabTile.cpp
        ${HANDHELD}/world/level/tile/SandTile.cpp
        ${HANDHELD}/world/level/tile/NetherReactorPattern.cpp
        ${HANDHELD}/world/level/tile/CropTile.cpp
        ${HANDHELD}/world/level/tile/Tile.cpp
        ${HANDHELD}/world/level/tile/GrassTile.cpp
        ${HANDHELD}/world/level/tile/Mushroom.cpp
        ${HANDHELD}/world/level/tile/BedTile.cpp
        ${HANDHELD}/world/level/tile/entity/TileEntity.cpp
        ${HANDHELD}/world/level/tile/entity/NetherReactorTileEntity.cpp
        ${HANDHELD}/world/level/tile/entity/SignTileEntity.cpp
        ${HANDHELD}/world/level/tile/entity/FurnaceTileEntity.cpp
        ${HANDHELD}/world/level/tile/entity/ChestTileEntity.cpp
        ${HANDHELD}/world/level/tile/LightGemTile.cpp
        ${HANDHELD}/world/level/tile/EntityTile.cpp
        ${HANDHELD}/world/level/tile/StemTile.cpp
        ${HANDHELD}/world/level/tile/MelonTile.cpp
        ${HANDHELD}/world/level/tile/TrapDoorTile.cpp
        ${HANDHELD}/world/level/tile/ChestTile.cpp
        ${HANDHELD}/world/level/biome/Biome.cpp
        ${HANDHELD}/world/level/biome/BiomeSource.cpp
        ${HANDHELD}/world/level/dimension/Dimension.cpp
        ${HANDHELD}/world/level/Region.cpp
        ${HANDHELD}/world/entity/Entity.cpp
        ${HANDHELD}/world/entity/monster/Creeper.cpp
        ${HANDHELD}/world/entity/monster/Monster.cpp
        ${HANDHELD}/world/entity/monster/PigZombie.cpp
        ${HANDHELD}/world/entity/monster/Spider.cpp
        ${HANDHELD}/world/entity/monster/Skeleton.cpp
        ${HANDHELD}/world/entity/monster/Zombie.cpp
        ${HANDHELD}/world/entity/PathfinderMob.cpp
        ${HANDHELD}/world/entity/MobCategory.cpp
        ${HANDHELD}/world/entity/SynchedEntityData.cpp
        ${HANDHELD}/world/entity/EntityFactory.cpp
        ${HANDHELD}/world/entity/FlyingMob.cpp
        ${HANDHELD}/world/entity/Mob.cpp
        ${HANDHELD}/world/entity/player/Player.cpp
        ${HANDHELD}/world/entity/player/Inventory.cpp
        ${HANDHELD}/world/entity/projectile/Arrow.cpp
        ${HANDHELD}/world/entity/projectile/Throwable.cpp
        ${HANDHELD}/world/entity/animal/Chicken.cpp
        ${HANDHELD}/world/entity/animal/Sheep.cpp
        ${HANDHELD}/world/entity/animal/Animal.cpp
        ${HANDHELD}/world/entity/animal/Pig.cpp
        ${HANDHELD}/world/entity/animal/Cow.cpp
        ${HANDHELD}/world/entity/animal/WaterAnimal.cpp
        ${HANDHELD}/world/entity/HangingEntity.cpp
        ${HANDHELD}/world/entity/ai/control/MoveControl.cpp
        ${HANDHELD}/world/entity/Painting.cpp
        ${HANDHELD}/world/entity/item/PrimedTnt.cpp
        ${HANDHELD}/world/entity/item/FallingTile.cpp
        ${HANDHELD}/world/entity/item/TripodCamera.cpp
        ${HANDHELD}/world/entity/item/ItemEntity.cpp
        ${HANDHELD}/world/entity/Motive.cpp
        ${HANDHELD}/world/entity/AgableMob.cpp
        ${HANDHELD}/world/item/ArmorItem.cpp
        ${HANDHELD}/world/item/HangingEntityItem.cpp
        ${HANDHELD}/world/item/PickaxeItem.cpp
        ${HANDHELD}/world/item/DyePowderItem.cpp
        ${HANDHELD}/world/item/BedItem.cpp
        ${HANDHELD}/world/item/crafting/ToolRecipes.cpp
        ${HANDHELD}/world/item/crafting/StructureRecipes.cpp
        ${HANDHELD}/world/item/crafting/FurnaceRecipes.cpp
        ${HANDHELD}/world/item/crafting/Recipes.cpp
        ${HANDHELD}/world/item/crafting/ArmorRecipes.cpp
        ${HANDHELD}/world/item/crafting/Recipe.cpp
        ${HANDHELD}/world/item/crafting/OreRecipes.cpp
        ${HANDHELD}/world/item/crafting/WeaponRecipes.cpp
        ${HANDHELD}/world/item/Item.cpp
        ${HANDHELD}/world/item/ShovelItem.cpp
        ${HANDHELD}/world/item/ItemInstance.cpp
        ${HANDHELD}/world/item/HatchetItem.cpp
        ${HANDHELD}/world/item/HoeItem.cpp
        ${HANDHELD}/world/Direction.cpp
        ${HANDHELD}/NinecraftApp.cpp
        ${HANDHELD}/util/DataIO.cpp
        ${HANDHELD}/util/PerfTimer.cpp
        ${HANDHELD}/util/CtrFrameTiming.cpp
        ${HANDHELD}/util/StringUtils.cpp
        ${HANDHELD}/util/Mth.cpp
        ${HANDHELD}/util/PerfRenderer.cpp
        ${HANDHELD}/util/CheckNew3DS.cpp
        ${HANDHELD}/server/ServerPlayer.cpp
        ${HANDHELD}/server/CreatorLevel.cpp
        ${HANDHELD}/server/ArgumentsSettings.cpp
        ${HANDHELD}/server/ServerLevel.cpp
        ${HANDHELD}/Performance.cpp
        ${HANDHELD}/client/Options.cpp
        ${HANDHELD}/client/Minecraft.cpp
        ${HANDHELD}/client/model/PigModel.cpp
        ${HANDHELD}/client/model/ChickenModel.cpp
        ${HANDHELD}/client/model/HumanoidModel.cpp
        ${HANDHELD}/client/model/SheepModel.cpp
        ${HANDHELD}/client/model/SheepFurModel.cpp
        ${HANDHELD}/client/model/CowModel.cpp
        ${HANDHELD}/client/model/geom/Cube.cpp
        ${HANDHELD}/client/model/geom/Polygon.cpp
        ${HANDHELD}/client/model/geom/ModelPart.cpp
        ${HANDHELD}/client/model/QuadrupedModel.cpp
        ${HANDHELD}/client/renderer/GameRenderer.cpp
        ${HANDHELD}/client/renderer/TileRenderer.cpp
        ${HANDHELD}/client/renderer/ptexture/DynamicTexture.cpp
        ${HANDHELD}/client/renderer/culling/Frustum.cpp
        ${HANDHELD}/client/renderer/gles.cpp
        ${HANDHELD}/client/renderer/LevelRenderer.cpp
        ${HANDHELD}/client/renderer/RenderChunk.cpp
        ${HANDHELD}/client/renderer/Tesselator.cpp
        ${HANDHELD}/client/renderer/entity/ChickenRenderer.cpp
        ${HANDHELD}/client/renderer/entity/EntityRenderer.cpp
        ${HANDHELD}/client/renderer/entity/PlayerRenderer.cpp
        ${HANDHELD}/client/renderer/entity/PaintingRenderer.cpp
        ${HANDHELD}/client/renderer/entity/ItemRenderer.cpp
        ${HANDHELD}/client/renderer/entity/FallingTileRenderer.cpp
        ${HANDHELD}/client/renderer/entity/ArrowRenderer.cpp
        ${HANDHELD}/client/renderer/entity/SheepRenderer.cpp
        ${HANDHELD}/client/renderer/entity/TntRenderer.cpp
        ${HANDHELD}/client/renderer/entity/MobRenderer.cpp
        ${HANDHELD}/client/renderer/entity/EntityRenderDispatcher.cpp
        ${HANDHELD}/client/renderer/entity/HumanoidMobRenderer.cpp
        ${HANDHELD}/client/renderer/entity/ItemSpriteRenderer.cpp
        ${HANDHELD}/client/renderer/entity/TripodCameraRenderer.cpp
        ${HANDHELD}/client/renderer/Chunk.cpp
        ${HANDHELD}/client/renderer/MeshWorker.cpp
        ${HANDHELD}/client/renderer/ItemInHandRenderer.cpp
        ${HANDHELD}/client/renderer/RenderList.cpp
        ${HANDHELD}/client/renderer/Textures.cpp
        ${HANDHELD}/client/renderer/tileentity/SignRenderer.cpp
        ${HANDHELD}/client/renderer/tileentity/ChestRenderer.cpp
        ${HANDHELD}/client/renderer/tileentity/TileEntityRenderer.cpp
        ${HANDHELD}/client/renderer/tileentity/TileEntityRenderDispatcher.cpp
        ${HANDHELD}/client/renderer/EntityTileRenderer.cpp
        ${HANDHELD}/client/MouseHandler.cpp
        ${HANDHELD}/client/player/input/KeyboardInput.cpp
        ${HANDHELD}/client/player/input/touchscreen/TouchscreenInput.cpp
        ${HANDHELD}/client/player/RemotePlayer.cpp
        ${HANDHELD}/client/player/LocalPlayer.cpp
        ${HANDHELD}/client/OptionsFile.cpp
        ${HANDHELD}/client/OptionStrings.cpp
        ${HANDHELD}/client/sound/SoundEngine.cpp
        ${HANDHELD}/client/sound/Sound.cpp
        ${HANDHELD}/client/gamemode/CreativeMode.cpp
        ${HANDHELD}/client/gamemode/SurvivalMode.cpp
        ${HANDHELD}/client/gamemode/GameMode.cpp
        ${HANDHELD}/client/gamemode/CreatorMode.cpp
        ${HANDHELD}/client/particle/ParticleEngine.cpp
        ${HANDHELD}/client/particle/Particle.cpp
        ${HANDHELD}/client/gui/Screen.cpp
        ${HANDHELD}/client/gui/GuiComponent.cpp
        ${HANDHELD}/client/gui/Gui.cpp
        ${HANDHELD}/client/gui/Font.cpp
        ${HANDHELD}/client/gui/components/OptionsPane.cpp
        ${HANDHELD}/client/gui/components/ScrolledSelectionList.cpp
        ${HANDHELD}/client/gui/components/InventoryPane.cpp
        ${HANDHELD}/client/gui/components/GButton.cpp
        ${HANDHELD}/client/gui/components/TextBox.cpp
        ${HANDHELD}/client/gui/components/ImageButton.cpp
        ${HANDHELD}/client/gui/components/SmallButton.cpp
        ${HANDHELD}/client/gui/components/OptionsGroup.cpp
        ${HANDHELD}/client/gui/components/RolledSelectionListV.cpp
        ${HANDHELD}/client/gui/components/LargeImageButton.cpp
        ${HANDHELD}/client/gui/components/GuiElementContainer.cpp
        ${HANDHELD}/client/gui/components/GuiElement.cpp
        ${HANDHELD}/client/gui/components/RolledSelectionListH.cpp
        ${HANDHELD}/client/gui/components/ScrollingPane.cpp
        ${HANDHELD}/client/gui/components/Slider.cpp
        ${HANDHELD}/client/gui/components/Button.cpp
        ${HANDHELD}/client/gui/components/OptionsItem.cpp
        ${HANDHELD}/client/gui/components/ItemPane.cpp
        ${HANDHELD}/client/gui/components/NinePatch.cpp
        ${HANDHELD}/client/gui/screens/StartMenuScreen.cpp
        ${HANDHELD}/client/gui/screens/InBedScreen.cpp
        ${HANDHELD}/client/gui/screens/IngameBlockSelectionScreen.cpp
        ${HANDHELD}/client/gui/screens/RenameMPLevelScreen.cpp
        ${HANDHELD}/client/gui/screens/touch/TouchJoinGameScreen.cpp
        ${HANDHELD}/client/gui/screens/touch/TouchSelectWorldScreen.cpp
        ${HANDHELD}/client/gui/screens/touch/TouchStartMenuScreen.cpp
        ${HANDHELD}/client/gui/screens/touch/TouchCreateWorldScreen.cpp
        ${HANDHELD}/client/gui/screens/touch/TouchIngameBlockSelectionScreen.cpp
        ${HANDHELD}/client/gui/screens/UploadPhotoScreen.cpp
        ${HANDHELD}/client/gui/screens/ArmorScreen.cpp
        ${HANDHELD}/client/gui/screens/SimpleChooseLevelScreen.cpp
        ${HANDHELD}/client/gui/screens/ChestScreen.cpp
        ${HANDHELD}/client/gui/screens/ConfirmScreen.cpp
        ${HANDHELD}/client/gui/screens/TextEditScreen.cpp
        ${HANDHELD}/client/gui/screens/ScreenChooser.cpp
        ${HANDHELD}/client/gui/screens/crafting/CraftingFilters.cpp
        ${HANDHELD}/client/gui/screens/crafting/StonecutterScreen.cpp
        ${HANDHELD}/client/gui/screens/crafting/WorkbenchScreen.cpp
        ${HANDHELD}/client/gui/screens/crafting/PaneCraftingScreen.cpp
        ${HANDHELD}/client/gui/screens/FurnaceScreen.cpp
        ${HANDHELD}/client/gui/screens/ChatScreen.cpp
        ${HANDHELD}/client/gui/screens/OptionsScreen.cpp
        ${HANDHELD}/client/gui/screens/ProgressScreen.cpp
        ${HANDHELD}/client/gui/screens/DeathScreen.cpp
        ${HANDHELD}/client/gui/screens/ChooseLevelScreen.cpp
        ${HANDHELD}/client/gui/screens/SelectWorldScreen.cpp
        ${HANDHELD}/client/gui/screens/JoinGameScreen.cpp
        ${HANDHELD}/client/gui/screens/PauseScreen.cpp
        ${HANDHELD}/client/IConfigListener.cpp
        ${HANDHELD}/locale/I18n.cpp

        ${HANDHELD}/platform/audio/SoundSystemCtr.cpp

        ${HANDHELD}/main_ctr.h
        ${HANDHELD}/AppPlatform_ctr.h
)

target_include_directories(${PROJECT_NAME} PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}/include
        ${CMAKE_CURRENT_LIST_DIR}/../../lib/NovaGL/include
        ${CMAKE_CURRENT_LIST_DIR}/../../lib/SDL-N3DS_NovaGL/include
        $ENV{DEVKITPRO}/portlibs/3ds/include
        ${CMAKE_CURRENT_BINARY_DIR}
)

target_link_directories(${PROJECT_NAME} PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}/lib
        ${CMAKE_CURRENT_LIST_DIR}/../../lib
        $ENV{DEVKITPRO}/portlibs/3ds/lib
)

target_link_libraries(${PROJECT_NAME} PUBLIC
        NovaGL
        citro3d
        citro2d
        png
        z
        m
        raknet
)
target_link_options(${PROJECT_NAME} PRIVATE -Wl,--allow-multiple-definition)
# === ROMFS GENERATION ===
set(ROMFS_STAGING_DIR "${CMAKE_CURRENT_BINARY_DIR}/romfs_staging")
file(MAKE_DIRECTORY ${ROMFS_STAGING_DIR})

add_custom_target(prepare_romfs ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory ${ROMFS_STAGING_DIR}
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${ASSETS_DIR}/images ${ROMFS_STAGING_DIR}/images
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${ASSETS_DIR}/fonts ${ROMFS_STAGING_DIR}/fonts
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${ASSETS_DIR}/lang ${ROMFS_STAGING_DIR}/lang
)
add_dependencies(${PROJECT_NAME} prepare_romfs)

ctr_create_3dsx(${PROJECT_NAME}
        #SMDH ${PROJECT_NAME}.smdh
        ROMFS ${ROMFS_STAGING_DIR}
)

set(APP_TITLE "Minecraft PE")
set(APP_DESCRIPTION "Minecraft Pocket Edition")
set(APP_AUTHOR "Saku")
set(APP_PRODUCT_CODE "CTR-P-MCPE")
set(APP_UNIQUE_ID "0xEFAD0")
set(APP_VERSION_MAJOR "0")
set(APP_VERSION_MINOR "6")
set(APP_VERSION_MICRO "1")

set(APP_RSF "${CMAKE_SOURCE_DIR}/3ds/template.rsf")
set(APP_ICON "${CMAKE_SOURCE_DIR}/3ds/icon.png")
set(BANNER_IMAGE "${CMAKE_SOURCE_DIR}/3ds/banner.png")
set(BANNER_AUDIO "${CMAKE_SOURCE_DIR}/3ds/banner_audio.wav")
# Optional prebuilt banner (CBMD/.bnr exported from a console, e.g.
# ~/mcpe-ctr-work/n3ds-banner/banner.bin): when set and present, it is
# used as-is instead of the bannertool-generated banner. The file is a
# local asset — never commit it.
set(MCPE_BANNER_FILE "" CACHE FILEPATH "Prebuilt CBMD banner to embed instead of generating one")

find_program(BANNERTOOL NAMES bannertool HINTS "$ENV{DEVKITPRO}/tools/bin")
find_program(MAKEROM NAMES makerom HINTS "$ENV{DEVKITPRO}/tools/bin")

if(BANNERTOOL AND MAKEROM)
    add_custom_command(
            OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/minecraftcpp.smdh"
            COMMAND ${BANNERTOOL} makesmdh
            -s "${APP_TITLE}"
            -l "${APP_DESCRIPTION}"
            -p "${APP_AUTHOR}"
            -i "${APP_ICON}"
            -o "${CMAKE_CURRENT_BINARY_DIR}/minecraftcpp.smdh"
            DEPENDS "${APP_ICON}"
            COMMENT "Building SMDH icon..."
    )

    if(MCPE_BANNER_FILE AND EXISTS "${MCPE_BANNER_FILE}")
        add_custom_command(
                OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/minecraftcpp.bnr"
                COMMAND ${CMAKE_COMMAND} -E copy "${MCPE_BANNER_FILE}" "${CMAKE_CURRENT_BINARY_DIR}/minecraftcpp.bnr"
                DEPENDS "${MCPE_BANNER_FILE}"
                COMMENT "Using prebuilt banner ${MCPE_BANNER_FILE}..."
        )
    else()
        add_custom_command(
                OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/minecraftcpp.bnr"
                COMMAND ${BANNERTOOL} makebanner
                -i "${BANNER_IMAGE}"
                -a "${BANNER_AUDIO}"
                -o "${CMAKE_CURRENT_BINARY_DIR}/minecraftcpp.bnr"
                DEPENDS "${BANNER_IMAGE}" "${BANNER_AUDIO}"
                COMMENT "Building Banner..."
        )
    endif()

    add_custom_command(
            OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/minecraftcpp.cia"
            COMMAND ${MAKEROM} -f cia -o "${CMAKE_CURRENT_BINARY_DIR}/minecraftcpp.cia"
            -DAPP_ENCRYPTED=false
            -rsf "${APP_RSF}"
            -target t
            -exefslogo
            -elf "$<TARGET_FILE:minecraftcpp>"
            -icon "${CMAKE_CURRENT_BINARY_DIR}/minecraftcpp.smdh"
            -banner "${CMAKE_CURRENT_BINARY_DIR}/minecraftcpp.bnr"
            -DAPP_TITLE="${APP_TITLE}"
            -DAPP_PRODUCT_CODE="${APP_PRODUCT_CODE}"
            -DAPP_UNIQUE_ID="${APP_UNIQUE_ID}"
            -DAPP_ROMFS="${ROMFS_STAGING_DIR}"
            -DAPP_MAX_CPU="${MCPE_MAX_CPU}"
            -DAPP_SYSTEM_MODE="80MB"
            -DAPP_SYSTEM_MODE_EXT="124MB"
            -major "${APP_VERSION_MAJOR}"
            -minor "${APP_VERSION_MINOR}"
            -micro "${APP_VERSION_MICRO}"
            DEPENDS minecraftcpp
            "${APP_RSF}"
            "${CMAKE_CURRENT_BINARY_DIR}/minecraftcpp.smdh"
            "${CMAKE_CURRENT_BINARY_DIR}/minecraftcpp.bnr"
            COMMENT "Building minecraftcpp.cia..."
    )

    add_custom_target(minecraftcpp_cia
            DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/minecraftcpp.cia"
    )
else()
    message(WARNING "bannertool or makerom not found in devkitPro/tools/bin! CIA generation target is disabled.")
endif()
