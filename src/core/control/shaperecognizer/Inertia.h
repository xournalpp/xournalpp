/*
 * Xournal++
 *
 * Part of the Xournal shape recognizer
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <span>

class Point;

class Inertia {
public:
    Inertia();
    Inertia(const Inertia& inertia);
    virtual ~Inertia();

public:
    /* Compute normalized quantities */
    double centerX() const;  // x coordinate of the center of mass
    double centerY() const;  // y coordinate of the center of mass

    double xx() const;  // variance of x
    double xy() const;  // covariance of x and y
    double yy() const;  // variance of y

    /**
     * @brief Compute the radius of the circle if the stroke is a circle.
     * @return The radius of the circle.
     */
    double rad() const;

    double det() const;

    double getMass() const;

    /**
     * @brief Accumulate the mass and moments of the stroke by adding (coef = 1) or removing (coef = -1) a segment.
     */
    void increase(Point p1, Point p2, int coef);
    /**
     * @brief Calculate the mass and moments of the stroke over the given points.
     */
    void calc(std::span<const Point> points);

private:
    double mass{};  // sum of the lengths between consecutive points
    double sx{};    // sum of weighted x
    double sy{};    // sum of weighted y
    double sxx{};   // sum of weighted x^2
    double sxy{};   // sum of weighted x*y
    double syy{};   // sum of weighted y^2
};
