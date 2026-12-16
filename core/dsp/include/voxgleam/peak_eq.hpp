#pragma once
#include <cmath>
struct PeakEQ {
 double b0,b1,b2,a1,a2,z1=0,z2=0;
 explicit PeakEQ(unsigned rate) {
  constexpr double pi=3.14159265358979323846;
  const double w=2*pi*2800/rate,A=std::pow(10.,3./40),alpha=std::sin(w)/2,c=std::cos(w),a0=1+alpha/A;
  b0=(1+alpha*A)/a0; b1=-2*c/a0; b2=(1-alpha*A)/a0;
  a1=-2*c/a0; a2=(1-alpha/A)/a0;
 }
 float operator()(float x) noexcept {
  const double y=b0*x+z1; z1=b1*x-a1*y+z2; z2=b2*x-a2*y;
  const auto f=static_cast<float>(y);
  return f;
 }
};
