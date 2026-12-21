#pragma once
#include <cstddef>
#include <utility>
namespace apporder {
// Move only payloads. Geometry and section marker stay in their original slots.
template<class Rows,class Eligible>
bool Move(Rows& rows,int from,int to,Eligible eligible){
    if(from<0||to<0||from==to||(std::size_t)from>=rows.size()||(std::size_t)to>=rows.size())return false;
    if(!eligible(rows[from])||!eligible(rows[to]))return false;
    int step=from<to?1:-1;
    for(int i=from;i!=to;i+=step)if(!eligible(rows[i+step]))return false;
    auto value=rows[from].res;
    for(int i=from;i!=to;i+=step)rows[i].res=rows[i+step].res;
    rows[to].res=value;
    return true;
}
}
