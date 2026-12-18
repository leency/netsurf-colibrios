/*
 * ====================================================
 * Copyright (C) 1993 by Sun Microsystems, Inc. All rights reserved.
 *
 * Developed at SunPro, a Sun Microsystems, Inc. business.
 * Permission to use, copy, modify, and distribute this
 * software is freely granted, provided that this notice
 * is preserved.
 * ====================================================
 */

/*
 * from: @(#)fdlibm.h 5.1 93/09/24
 * $FreeBSD$
 */

#ifndef mozilla_imported_fdlibm_h
#define mozilla_imported_fdlibm_h


double	nsk_fd_acos(double);
double	nsk_fd_asin(double);
double	nsk_fd_atan(double);
double	nsk_fd_atan2(double, double);

double	nsk_fd_cos(double);
double	nsk_fd_sin(double);
double	nsk_fd_tan(double);

double	nsk_fd_cosh(double);
double	nsk_fd_sinh(double);
double	nsk_fd_tanh(double);

double	nsk_fd_exp(double);
double	nsk_fd_log(double);
double	nsk_fd_log10(double);

double	nsk_fd_pow(double, double);
double	nsk_fd_fabs(double);

double	nsk_fd_floor(double);
double	nsk_fd_trunc(double);
double	nsk_fd_ceil(double);

double	nsk_fd_acosh(double);
double	nsk_fd_asinh(double);
double	nsk_fd_atanh(double);
double	nsk_fd_cbrt(double);
double	nsk_fd_expm1(double);
double	nsk_fd_hypot(double, double);
double	nsk_fd_log1p(double);
double	nsk_fd_log2(double);
double	nsk_fd_rint(double);
double	nsk_fd_copysign(double, double);
double	nsk_fd_nearbyint(double);
double	nsk_fd_scalbn(double, int);

float	nsk_fd_ceilf(float);
float	nsk_fd_floorf(float);

float	nsk_fd_nearbyintf(float);
float	nsk_fd_rintf(float);
float	nsk_fd_truncf(float);


#endif /* mozilla_imported_fdlibm_h */
