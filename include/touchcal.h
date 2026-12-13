// touchcal.h - touch calibration for the CYD: a least-squares affine map from raw XPT2046 values
// to pixels of the default (unturned) screen. Pure math, no Arduino types, so it can be tested on a PC.
//   sx = c[0] * rawX + c[1] * rawY + c[2]
//   sy = c[3] * rawX + c[4] * rawY + c[5]
// This covers swapped axes, inverted axes, offsets and a small skew in one step.
#pragma once
#include <math.h>

constexpr int TOUCHCAL_POINTS = 5;          // four corners and the centre
constexpr double TOUCHCAL_MAX_RMS_PX = 12.0; // a fit worse than this is rejected (a bad tap, a slip)

// Solves the 3x3 system m * x = v by Gaussian elimination with partial pivoting.
// Returns false when the system is singular (for example, all taps on one line).
inline bool touchCalSolve3(double m[3][3], const double v[3], double x[3]) {
    double a[3][4];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) a[i][j] = m[i][j];
        a[i][3] = v[i];
    }
    for (int col = 0; col < 3; col++) {
        int pivot = col;
        for (int r = col + 1; r < 3; r++)
            if (fabs(a[r][col]) > fabs(a[pivot][col])) pivot = r;
        if (fabs(a[pivot][col]) < 1e-9) return false;
        for (int j = 0; j < 4; j++) { double t = a[col][j]; a[col][j] = a[pivot][j]; a[pivot][j] = t; }
        for (int r = 0; r < 3; r++) {
            if (r == col) continue;
            double f = a[r][col] / a[col][col];
            for (int j = col; j < 4; j++) a[r][j] -= f * a[col][j];
        }
    }
    for (int i = 0; i < 3; i++) x[i] = a[i][3] / a[i][i];
    return true;
}

// Fits coef[6] to the calibration taps. rawX/rawY are what the panel reported, targetX/targetY are
// the pixels the user was asked to hit. Returns false if the taps are degenerate or the fit is poor;
// rmsPx (optional) receives the residual in pixels.
inline bool touchCalFit(const int rawX[], const int rawY[], const int targetX[], const int targetY[],
                        double coef[6], double* rmsPx = nullptr) {
    // normal equations for features [rawX, rawY, 1]
    double m[3][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
    double vx[3] = {0, 0, 0}, vy[3] = {0, 0, 0};
    for (int i = 0; i < TOUCHCAL_POINTS; i++) {
        double f[3] = {(double)rawX[i], (double)rawY[i], 1.0};
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) m[r][c] += f[r] * f[c];
            vx[r] += f[r] * targetX[i];
            vy[r] += f[r] * targetY[i];
        }
    }
    double cx[3], cy[3];
    if (!touchCalSolve3(m, vx, cx) || !touchCalSolve3(m, vy, cy)) return false;
    for (int k = 0; k < 3; k++) { coef[k] = cx[k]; coef[k + 3] = cy[k]; }

    double sumSq = 0;
    for (int i = 0; i < TOUCHCAL_POINTS; i++) {
        double ex = coef[0] * rawX[i] + coef[1] * rawY[i] + coef[2] - targetX[i];
        double ey = coef[3] * rawX[i] + coef[4] * rawY[i] + coef[5] - targetY[i];
        sumSq += ex * ex + ey * ey;
    }
    double rms = sqrt(sumSq / (2.0 * TOUCHCAL_POINTS));
    if (rmsPx) *rmsPx = rms;
    return rms <= TOUCHCAL_MAX_RMS_PX;
}

// Applies coef to one raw point, giving pixels of the default orientation.
inline void touchCalApply(const double coef[6], int rawX, int rawY, int& sx, int& sy) {
    sx = (int)lround(coef[0] * rawX + coef[1] * rawY + coef[2]);
    sy = (int)lround(coef[3] * rawX + coef[4] * rawY + coef[5]);
}
