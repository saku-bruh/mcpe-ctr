#ifdef __3DS__
#include "CtrFrameTiming.h"

const char* CtrFrameTiming::names[CtrFrameTiming::STAGE_COUNT] = {
	"input",
	"gpuwait",
	"net",
	"lrTk",
	"lvlTk",
	"tick",
	"lights",
	"sound",
	"pick",
	"uDC",
	"setup",
	"terrain0",
	"terrain1",
	"entities",
	"particles",
	"water",
	"hand",
	"gui",
	"present"
};

float CtrFrameTiming::curMs[CtrFrameTiming::STAGE_COUNT] = {};
float CtrFrameTiming::lastMs[CtrFrameTiming::STAGE_COUNT] = {};
float CtrFrameTiming::winMaxMs[CtrFrameTiming::STAGE_COUNT] = {};
u64   CtrFrameTiming::stageStart[CtrFrameTiming::STAGE_COUNT] = {};
s64   CtrFrameTiming::idleTicksAcc = 0;
float CtrFrameTiming::totalMs = 0;
int   CtrFrameTiming::fps = 0;
float CtrFrameTiming::frameRing[240] = {};
int   CtrFrameTiming::ringPos = 0;
int   CtrFrameTiming::ringCount = 0;
int   CtrFrameTiming::miss33Count = 0;
int   CtrFrameTiming::missStageCount[CtrFrameTiming::STAGE_COUNT] = {};

void CtrFrameTiming::frameStats(float& avg, float& p95, float& p99, float& max)
{
	avg = p95 = p99 = max = 0;
	const int n = ringCount < 120 ? ringCount : 120;
	if (n <= 0)
		return;
	float sorted[120];
	for (int i = 0; i < n; i++) {
		int idx = ringPos - 1 - i;
		idx %= 240;
		if (idx < 0) idx += 240;
		sorted[i] = frameRing[idx];
	}
	for (int i = 1; i < n; i++) {
		float v = sorted[i];
		int j = i - 1;
		while (j >= 0 && sorted[j] > v) {
			sorted[j + 1] = sorted[j];
			j--;
		}
		sorted[j + 1] = v;
	}
	float sum = 0;
	for (int i = 0; i < n; i++) sum += sorted[i];
	avg = sum / (float)n;
	p95 = sorted[(int)(0.95f * (float)(n - 1))];
	p99 = sorted[(int)(0.99f * (float)(n - 1))];
	max = sorted[n - 1];
}

int CtrFrameTiming::consumeMiss33(const char*& worstStageName)
{
	const int count = miss33Count;
	int worst = -1, worstN = 0;
	for (int i = 0; i < STAGE_COUNT; i++) {
		if (missStageCount[i] > worstN) {
			worstN = missStageCount[i];
			worst = i;
		}
		missStageCount[i] = 0;
	}
	miss33Count = 0;
	worstStageName = worst >= 0 ? names[worst] : "-";
	return count;
}
float CtrFrameTiming::_fpsAcc = 0;
int   CtrFrameTiming::_fpsFrames = 0;
u64   CtrFrameTiming::_lastFrameTick = 0;

#endif // __3DS__
