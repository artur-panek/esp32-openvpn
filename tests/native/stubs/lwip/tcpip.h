#pragma once
void fakeLockCore();
void fakeUnlockCore();
#define LOCK_TCPIP_CORE() fakeLockCore()
#define UNLOCK_TCPIP_CORE() fakeUnlockCore()
