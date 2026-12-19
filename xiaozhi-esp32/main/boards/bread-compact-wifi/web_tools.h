#ifndef WEB_TOOLS_H
#define WEB_TOOLS_H

#include <string>

namespace WebTools {
    std::string GetWeather(const std::string& city);
    std::string GetGoldPrice();
    std::string SearchWikipedia(const std::string& query);
    std::string WebSearch(const std::string& query);
}

#endif // WEB_TOOLS_H
