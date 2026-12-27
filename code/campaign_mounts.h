#pragma once
#include <string>
#include <vector>

namespace mc2::shell {
// Separate banks in the same physical region don't share capacity. Prefer a
// dedicated bank and keep a multi-purpose one for a weapon that needs it.
struct Bank
{
	std::string region, zone, kind;
	int slots = 0, used = 0;
	bool accepts( const std::string& type, int width ) const
	{
		return !type.empty() && ( kind == type || kind == "Omni" ) && width > 0 && width <= slots - used;
	}
};

inline int occupy( std::vector<Bank>& banks, const std::string& region, const std::string& type, int width )
{
	for ( bool universal : { false, true } )
		for ( int i = 0; i < static_cast<int>( banks.size() ); ++i )
		{
			auto& bank = banks[i];
			if ( bank.region == region && ( bank.kind == "Omni" ) == universal && bank.accepts( type, width ) )
			{
				bank.used += width;
				return i;
			}
		}
	return -1;
}
} // namespace mc2::shell
