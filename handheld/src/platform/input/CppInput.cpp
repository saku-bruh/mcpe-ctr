// Circle Pad Pro input over ir:USER (vendored client: iruser.c).
// All IR blocking happens on this thread; every wait is bounded
// and the stop flag is re-checked between waits, so startup,
// gameplay and quit can never hang on IR.
#include "CppInput.h"
#include "iruser.h"

#include <3ds.h>
#include <atomic>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <unistd.h>

#include "../log.h"

namespace {

const u8 CPP_DEVICE_ID = 1; // IrDeviceId::CirclePadPro (ctru-rs/Azahar)

std::atomic<bool> s_started{false};
std::atomic<bool> s_stop{false};
std::atomic<bool> s_done{false};
// True while a worker (possibly detached/stopping) still owns the
// ir:USER session. cppInputStart refuses to overlap a new worker
// with a still-exiting one (retries next frame instead of blocking).
std::atomic<bool> s_workerBusy{false};
aptHookCookie s_aptCookie;
bool s_aptHooked = false;

void cppAptHook(APT_HookType hook, void*) {
	// Suspend/sleep/exit: ask the worker to wind down. It is frozen
	// by the kernel while suspended and exits on the next loop check
	// after resume (handleController then restarts it if the CPP
	// scheme is still selected). Never blocks, never calls IPC here.
	if (hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONSLEEP || hook == APTHOOK_ONEXIT)
		s_stop.store(true);
}
std::atomic<int> s_dx{0};
std::atomic<int> s_dy{0};
pthread_t s_thread;
bool s_threadCreated = false;

void cppLog(const char* msg) {
#ifdef MCPE_DEBUG_LOGS
	char buf[128];
	snprintf(buf, sizeof(buf), "cppinput: %s\n", msg);
	FILE* f = fopen("sdmc:/3ds/minecraftpe/perf_log.txt", "a");
	if (f) { fputs(buf, f); fclose(f); }
	LOGI("%s", buf);
#endif
}

void* cppWorker(void*) {
	// Opt-in allocation (only while the Circle Pad Pro scheme is
	// selected -- see main_ctr.h): one linear page for the ir:USER
	// shared block (status 0x20 + 8 packet infos + 0x800 recv data
	// needs 0x840). linearAlloc is REQUIRED on HW: svcCreateMemoryBlock
	// only accepts memory that is its own block -- a malloc/static
	// address inside the main heap block fails iruserInit on hardware
	// (r10 HW: rc=0xe0e10fec; Azahar is lenient, HW is not). Freed at
	// thread exit.
	const u32 kSharedSize = 0x1000;
	const u32 kRecvSize = 0x800;
	const u32 kPacketCount = 8;
	void* sharedMem = linearAlloc(kSharedSize);
	if (!sharedMem) {
		cppLog("sharedMem alloc failed; CPP disabled");
		s_started.store(false);
		s_done.store(true);
		s_workerBusy.store(false);
		return NULL;
	}
	memset(sharedMem, 0, kSharedSize);
	{	// Step diagnostic: is ir:USER even reachable here?
		Handle probe = 0;
		Result prc = srvGetServiceHandle(&probe, "ir:USER");
		char pbuf[96];
		snprintf(pbuf, sizeof(pbuf), "ir:USER probe rc=0x%08lx", (unsigned long)prc);
		cppLog(pbuf);
		if (R_SUCCEEDED(prc)) svcCloseHandle(probe);
	}
	Result irc = iruserInit((u32*)sharedMem, kSharedSize, kRecvSize, kPacketCount);
	if (R_FAILED(irc)) {
		char ibuf[96];
		snprintf(ibuf, sizeof(ibuf), "iruserInit failed rc=0x%08lx; CPP disabled", (unsigned long)irc);
		cppLog(ibuf);
		linearFree(sharedMem);
		s_started.store(false);
		s_done.store(true);
		s_workerBusy.store(false);
		return NULL;
	}

	// Packet payload buffers (CPP input-response packets are a few
	// bytes; 0x100 each is generous). Thread-stack array, 1 KB total.
	u8 payloadBufs[4][0x100];
	IRUSER_Packet packets[4];
	for (int i = 0; i < 4; i++) {
		memset(&packets[i], 0, sizeof(packets[i]));
		packets[i].payload = payloadBufs[i];
	}

	bool connected = false;
	Handle recvEvent = 0;
	u64 lastGoodMs = 0;
	u64 lastPollReqMs = 0;
	cppLog("thread started (connect loop)");

	// Shared-memory status byte (IRUSER_StatusInfo::connection_status
	// at offset 8): the authoritative link state on HW and in
	// Azahar. WaitConnection/GetConnectionStatus IPCs are NOT used:
	// Azahar leaves them unimplemented, and polling shared memory
	// needs no blocking wait at all.
	volatile const u8* statusByte = (volatile const u8*)sharedMem + 8;
	u64 lastReqMs = 0;
	// RequireConnection backoff: 2 s doubling to 30 s while no
	// accessory answers (scheme is opt-in, but a CPP-scheme user
	// without the accessory plugged in should not be polled at 2 s
	// forever). Reset on connect.
	u64 reqIntervalMs = 2000;

	while (!s_stop.load()) {
		if (!connected) {
			s_dx.store(0);
			s_dy.store(0);
			if (*statusByte == (u8)CNSTATUS_Connected) {
				connected = true;
				lastGoodMs = 0;
				lastPollReqMs = 0;
				reqIntervalMs = 2000;
				cppLog("connected");
			} else {
				const u64 nowMs0 = (u64)(svcGetSystemTick() * 1000ULL / SYSCLOCK_ARM11);
				if (nowMs0 - lastReqMs >= reqIntervalMs) {
					IRUSER_RequireConnection(CPP_DEVICE_ID);
					lastReqMs = nowMs0;
					if (reqIntervalMs < 30000)
						reqIntervalMs *= 2;
				}
				// No accessory (common case): slow retry, no spam.
				for (int i = 0; i < 10 && !s_stop.load() && !connected; i++) {
					usleep(100 * 1000);
					if (*statusByte == (u8)CNSTATUS_Connected) {
						connected = true;
						lastGoodMs = 0;
						lastPollReqMs = 0;
						reqIntervalMs = 2000;
						cppLog("connected");
						break;
					}
				}
				continue;
			}
		}

		// Connected: ensure we have the receive event, then poll.
		if (!recvEvent) {
			if (R_FAILED(IRUSER_GetReceiveEvent(&recvEvent)))
				recvEvent = 0;
		}
		const u64 nowMs = (u64)(svcGetSystemTick() * 1000ULL / SYSCLOCK_ARM11);
		if (nowMs - lastPollReqMs >= 500) {
			iruserCPPRequestInputPolling(10);
			lastPollReqMs = nowMs;
		}
		if (recvEvent) {
			// 20 ms bounded wait (nanoseconds).
			svcWaitSynchronization(recvEvent, 20000000LL);
		} else {
			usleep(20 * 1000);
		}

		const u32 n = iruserGetNPackets(packets, 4);
		circlePadProInputResponse state;
		bool got = false;
		for (u32 i = 0; i < n; i++) {
			if (iruserGetCirclePadProState(&packets[i], &state))
				got = true; // last valid packet wins
		}
		if (got) {
			const int rawDx = (int)state.cstick.csPos.dx; // 0..4095, centre 2048
			const int rawDy = (int)state.cstick.csPos.dy;
			int dx = (rawDx - 2048) * 156 / 2048;
			int dy = (rawDy - 2048) * 156 / 2048;
			if (dx > 156) dx = 156; else if (dx < -156) dx = -156;
			if (dy > 156) dy = 156; else if (dy < -156) dy = -156;
			s_dx.store(dx);
			s_dy.store(dy);
			lastGoodMs = nowMs;
		} else if (lastGoodMs != 0 && nowMs - lastGoodMs > 1500) {
			// Stale link (sleep/HOME return, accessory off):
			// drop to zero and reconnect from scratch.
			cppLog("link stale, reconnecting");
			IRUSER_Disconnect();
			connected = false;
			lastGoodMs = 0;
			s_dx.store(0);
			s_dy.store(0);
		}
	}

	if (connected)
		IRUSER_Disconnect();
	if (recvEvent)
		svcCloseHandle(recvEvent);
	iruserExit();
	linearFree(sharedMem);
	cppLog("thread stopped");
	s_done.store(true);
	s_started.store(false);
	s_workerBusy.store(false); // last: releases cppInputStart
	return NULL;
}

} // namespace

void cppInputStart() {
	if (!s_aptHooked) {
		aptHook(&s_aptCookie, cppAptHook, NULL);
		s_aptHooked = true;
	}
	// Previous worker (detached/stopping) still owns ir:USER: defer
	// to a later frame rather than overlapping two sessions (and
	// never block the main thread waiting for it).
	if (s_workerBusy.load())
		return;
	bool expected = false;
	if (!s_started.compare_exchange_strong(expected, true))
		return;
	s_stop.store(false);
	s_done.store(false);
	s_workerBusy.store(true);
	if (pthread_create(&s_thread, NULL, cppWorker, NULL) == 0) {
		s_threadCreated = true;
	} else {
		cppLog("pthread_create failed; CPP disabled");
		s_started.store(false);
		s_done.store(true);
		s_workerBusy.store(false);
	}
}

void cppInputStop() {
	// ASYNC, never blocks the caller: r10 HW measured a 1378 ms input
	// stall from the old synchronous join poll here (worker stuck in
	// iruserInit IPC). The detach is safe: the worker touches only its
	// own allocations + these atomics, all its waits are bounded, and
	// cppInputStart refuses to overlap it (s_workerBusy). On process
	// exit the kernel reaps a still-exiting worker with the process.
	if (!s_started.load())
		return;
	s_stop.store(true);
	if (s_threadCreated) {
		pthread_detach(s_thread);
		s_threadCreated = false;
	}
	s_started.store(false);
	cppLog("stop requested (async)");
}

bool cppInputStarted() { return s_started.load(); }

void cppInputRead(int& dx, int& dy) {
	dx = s_dx.load();
	dy = s_dy.load();
}
