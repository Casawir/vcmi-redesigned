/*
 * SettingsTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/Engine/Settings.h"

#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/filesystem/ResourcePath.h"
#include "lib/json/JsonUtils.h"

namespace
{
const PlayerColor PLAYER(0);

class SettingsTest : public NullkillerTest, public ::testing::WithParamInterface<EMapDifficulty>
{
};
}

TEST_P(SettingsTest, readsTheSameLimitsOnEveryDifficulty)
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder.size(36, false)
		.playerActive(PLAYER)
		.hero({5, 5, 0}, HeroTypeID(0), PLAYER);
	startWithMap(std::move(builder), GetParam());

	const auto gateway = makeGateway(PLAYER);
	const auto & settings = *gateway->nullkiller->settings;
	const JsonNode & config = JsonUtils::assembleFromFiles("config/ai/nk2ai/nk2ai-settings");

	EXPECT_EQ(settings.getMaxPass(), config["maxPass"].Integer());
	EXPECT_EQ(settings.getMaxRoamingHeroes(), config["maxRoamingHeroes"].Integer());
	EXPECT_GT(settings.getMaxPass(), 0);
	EXPECT_GT(settings.getMaxRoamingHeroes(), 0);
}

INSTANTIATE_TEST_SUITE_P(AllDifficulties, SettingsTest, ::testing::Values(EMapDifficulty::EASY, EMapDifficulty::IMPOSSIBLE));
