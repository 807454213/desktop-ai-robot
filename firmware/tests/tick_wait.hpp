#pragma once
#include <windows.h>

// A Windows Sleep(2) can take an entire 15.6 ms clock tick, or several under load.
// Pace the virtual board using real elapsed time. Never manufacture ADC samples
// or advance the control clock while the test thread is descheduled.
class TickWait {
    HANDLE timer_=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                         TIMER_MODIFY_STATE|SYNCHRONIZE);
    int priority_=GetThreadPriority(GetCurrentThread());
public:
    TickWait() {
        if(priority_==THREAD_PRIORITY_NORMAL)
            SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_ABOVE_NORMAL);
    }
    TickWait(const TickWait&)=delete;
    ~TickWait() {
        if(timer_) CloseHandle(timer_);
        if(priority_==THREAD_PRIORITY_NORMAL) SetThreadPriority(GetCurrentThread(),priority_);
    }
    void operator()() const {
        LARGE_INTEGER due{};
        due.QuadPart=-20000; // relative, 2 ms in 100 ns units
        if(timer_ && SetWaitableTimer(timer_,&due,0,nullptr,nullptr,FALSE))
            WaitForSingleObject(timer_,INFINITE);
        else Sleep(2);
    }
};
