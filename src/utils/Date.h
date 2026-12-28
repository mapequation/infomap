/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef DATE_H_
#define DATE_H_

#include <ctime>
#include <iomanip>
#include <ostream>

namespace infomap {

class Date {
public:
  friend std::ostream& operator<<(std::ostream& out, const Date& date)
  {
    return out << std::put_time(std::localtime(&date.m_timeOfCreation), "%Y-%m-%d %H:%M:%S");
  }

private:
  std::time_t m_timeOfCreation = std::time(nullptr);
};

} // namespace infomap

#endif // DATE_H_
