#include "../mclib/timing.h"
#include "platform_windows.h"

//----------------------------------------------------------------------------------
DWORD MCTiming_GetTimeZoneInforation(void *timeData)
{
	// Get Time Zone information for this machine to calculate
	// Astronomy correctly.
	DWORD daylightSavingsInfo = GetTimeZoneInformation(static_cast<TIME_ZONE_INFORMATION *>(timeData));
	return daylightSavingsInfo;
}

//----------------------------------------------------------------------------------
DWORD MCTiming_GetTimeZoneInformationSize (void)
{
	return sizeof(TIME_ZONE_INFORMATION);
}

//----------------------------------------------------------------------------------
void MC_SYSTEMTIME::copyFromSystemTime (void *systemTime)
{
	SYSTEMTIME *sysTime = static_cast<SYSTEMTIME *>(systemTime);

	dwYear		   =	sysTime->wYear;
	dwMonth		   =	sysTime->wMonth;
	dwDayOfWeek	   =	sysTime->wDayOfWeek;
	dwDay		   =	sysTime->wDay;
	dwHour		   =	sysTime->wHour;
	dwMinute	   =	sysTime->wMinute;
	dwSecond	   =	sysTime->wSecond;
	dwMilliseconds =	sysTime->wMilliseconds;
}

//----------------------------------------------------------------------------------
void MCTiming_GetUTCSystemTimeFromInformation(DWORD daylightInfo, void *timeData, MC_SYSTEMTIME *systemTime)
{
	TIME_ZONE_INFORMATION *tzInfo = static_cast<TIME_ZONE_INFORMATION *>(timeData);

	SYSTEMTIME sysTime;
	GetSystemTime(&sysTime);

	long bias = tzInfo->Bias;
	if (daylightInfo == TIME_ZONE_ID_STANDARD)
	{
		bias += tzInfo->StandardBias;
	}
	else if (daylightInfo == TIME_ZONE_ID_DAYLIGHT)
	{
		bias += tzInfo->DaylightBias;
	}
	else		//Assume Standard
	{
		bias += tzInfo->StandardBias;
	}

	systemTime->copyFromSystemTime(&(sysTime));
}

//----------------------------------------------------------------------------------
