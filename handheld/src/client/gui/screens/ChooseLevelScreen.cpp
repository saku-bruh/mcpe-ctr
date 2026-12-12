#include "ChooseLevelScreen.h"
#include <algorithm>
#include <cctype>
#include <set>
#include "../../Minecraft.h"

void ChooseLevelScreen::init() {
	loadLevelSource();
}

void ChooseLevelScreen::loadLevelSource()
{
	LevelStorageSource* levelSource = minecraft->getLevelSource();
	levelSource->getLevelList(levels);
	std::sort(levels.begin(), levels.end());
}

std::string ChooseLevelScreen::getUniqueLevelName( const std::string& level ) {
	// SD cards are FAT (case-insensitive), so uniqueness must compare
	// case-insensitively or "World" and "world" collide on disk.
	std::set<std::string> Set;
	for (unsigned int i = 0; i < levels.size(); ++i) {
		std::string id = levels[i].id;
		for (size_t j = 0; j < id.size(); ++j)
			id[j] = (char)tolower((unsigned char)id[j]);
		Set.insert(id);
	}

	std::string s = level;
	while (true) {
		std::string probe = s;
		for (size_t j = 0; j < probe.size(); ++j)
			probe[j] = (char)tolower((unsigned char)probe[j]);
		if (Set.find(probe) == Set.end())
			break;
		s += "-";
	}
	return s;
}
