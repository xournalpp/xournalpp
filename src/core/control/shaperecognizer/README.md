# Shape Recognizer

This directory contains Xournal++'s classic geometric shape recognizer. It turns a
freehand stroke into a line, triangle, rectangle or circle, and is used by the
_Shape Recognizer_ drawing tool.

The model is pure geometry. It was originally written in `C` for Xournal and later
ported to C++. This document explains how it works, so that it can be maintained,
tuned, and eventually enhanced or replaced (for example by a machine-learning model).

> ⚠️ **Dense math ahead.** The [Inertia](#inertia) and [Segmentation](#segmentation) sections
> contain most of the math. For a short overview, see [Pipeline at a glance](#pipeline-at-a-glance).

The graphs referenced below were made with [Desmos](https://www.desmos.com/calculator).
Desmos does not support importing/exporting graphs, so links are provided instead:

- [SR_Line](https://www.desmos.com/calculator/rp3ygo3ccf)
- [SR_Circle](https://www.desmos.com/calculator/uhao4lbwxc)

## Contents

- [Overview](#overview)
- [Pipeline at a glance](#pipeline-at-a-glance)
- [Inertia](#inertia)
- [Segmentation](#segmentation)
- [Shape assembly](#shape-assembly)
- [Line and circle](#line-and-circle)
- [Limitations and extensions](#limitations-and-extensions)
- [Thresholds](#thresholds)

## Overview

### Where it runs

The recognizer is invoked when the user releases the pen while the
_Shape Recognizer_ tool is selected:

1. `StrokeHandler::onButtonReleaseEvent()` checks
   `ToolHandler::getDrawingType() == DRAWING_TYPE_SHAPE_RECOGNIZER`.
2. It constructs a fresh `ShapeRecognizer` and calls
   `ShapeRecognizer::recognizePatterns(stroke, strokeRecognizerMinSize)`.
3. If a shape is returned, `strokeRecognizerDetected()` replaces the freehand
   stroke with it (same style, optionally snapped to the grid) and records a
   `RecognizerUndoAction`.
4. If no shape is returned, the original stroke is added to the page unchanged.

### Input guard

`ShapeRecognizer::isStrokeLargeEnough()` rejects strokes before any geometry is
computed. A stroke must have:

- at least **3 points**, and
- a bounding-box diagonal of at least `strokeRecognizerMinSize`.

`strokeRecognizerMinSize` is a user setting (geometry in document units) and
defaults to **40** (`Settings::strokeRecognizerMinSize`).

### Files

| File                       | Responsibility                                                         |
| -------------------------- | ---------------------------------------------------------------------- |
| `ShapeRecognizer.{h,cpp}`  | Orchestrates the pipeline: segmentation, shape tests, output strokes   |
| `Inertia.{h,cpp}`          | Accumulates arc-length-weighted moments of a set of points             |
| `RecoSegment.{h,cpp}`      | Geometry of one recognized straight segment (center, angle, endpoints) |
| `CircleRecognizer.{h,cpp}` | Circle test and synthetic circle construction                          |
| `ShapeRecognizerConfig.h`  | All thresholds and the `RDEBUG` logging macro                          |

## Pipeline at a glance

`ShapeRecognizer::recognizePatterns()` runs the following steps in order:

```mermaid
flowchart TD
    A[Stroke released] --> B{isStrokeLargeEnough?}
    B -- no --> Z[keep freehand stroke]
    B -- yes --> C["findPolygonal(0, N-1, MAX_POLYGON_SIDES)"]
    C --> D{n > 0?}
    D -- yes --> E[optimizePolygonal]
    E --> F[append n segments to queue + calcSegmentGeometry]
    F --> G{tryTriangle?}
    G -- yes --> T[return triangle]
    G -- no --> H{tryRectangle?}
    H -- yes --> R[return rectangle]
    H -- no --> I{"n == 1 and det < LINE_MAX_DET?"}
    I -- yes --> L[return line]
    I -- no --> K{CircleRecognizer::recognize}
    D -- no --> K
    K -- yes --> O[return circle]
    K -- no --> Z
```

In words:

1. **Segment the stroke** with `findPolygonal()`. It recursively splits the point
   range into at most `MAX_POLYGON_SIDES` (4) straight pieces and returns the
   number of pieces `n`, the break indices in `brk[]`, and one `Inertia` per piece.
2. **Refine the breakpoints** with `optimizePolygonal()`, which reduces the
   "non-straightness" of the resulting pieces.
3. **Store the pieces** as `RecoSegment`s in `queue` and compute their geometry
   with `calcSegmentGeometry()`.
4. **Try to assemble shapes** from the most recent segments:
   - `tryTriangle()` needs the last 3 segments,
   - `tryRectangle()` needs the last 4 segments.
5. If the stroke produced exactly **one** segment and it is very line-like
   (`det < LINE_MAX_DET`), return a line.
6. Otherwise, **try a circle** with `CircleRecognizer::recognize()`.

> **Single-stroke limitation.** `ShapeRecognizer` is currently constructed per
> released stroke, so `queue` never contains segments from previous strokes. The
> queue can therefore only assemble triangles/rectangles out of segments of the
> _same_ stroke. The multi-stroke assembly implied by the queue design is dormant.

## Inertia

`Inertia` (in `Inertia.{h,cpp}`) models the stroke as a mass distribution: each small segment contributes mass proportional to its length, and the class accumulates the zero-, first- and second-order moments of that mass.

### Accumulated sums

`Inertia::increase(p1, p2, coef)` adds (`coef = +1`) or removes (`coef = -1`) one segment, with `dm = coef · |p2 − p1|`:

| Field  | Update                       | Meaning                  |
| ------ | ---------------------------- | ------------------------ |
| `mass` | `+= dm = coef · \|p2 − p1\|` | Arc length of the stroke |
| `sx`   | `+= dm · p1.x`               | Weighted sum of `x`      |
| `sy`   | `+= dm · p1.y`               | Weighted sum of `y`      |
| `sxx`  | `+= dm · p1.x²`              | Weighted sum of `x²`     |
| `syy`  | `+= dm · p1.y²`              | Weighted sum of `y²`     |
| `sxy`  | `+= dm · p1.x · p1.y`        | Weighted sum of `x·y`    |

`Inertia::calc(points)` resets all sums and calls `increase()` for every consecutive pair of points. The `coef = ±1` form lets `findPolygonal()` and `optimizePolygonal()` grow or shrink a segment incrementally, without recomputing it from scratch.

#### Sampling note

The moments use the first endpoint `p1` of each segment, not its midpoint. This is a left-endpoint quadrature of the arc-length integral. Consequently:

- the last point of a range contributes to `mass` (it is the end of the last segment) but not to the first and second moments, because it is never used as `p1`;
- the computed center of mass is biased by roughly half the average point spacing; the error becomes negligible for densely sampled strokes;
- `calc()` needs at least two points; `xx()`, `xy()`, `yy()`, `rad()` and `det()` return `0`
  when the mass or the spread is zero, while `centerX()` and `centerY()` assume a positive
  mass.

### Derived quantities

With `m = mass`, the getters combine the accumulated sums as follows:

| Getter      | Formula                       |
| ----------- | ----------------------------- |
| `centerX()` | `sx / m`                      |
| `centerY()` | `sy / m`                      |
| `xx()`      | `(sxx − sx²/m) / m`           |
| `yy()`      | `(syy − sy²/m) / m`           |
| `xy()`      | `(sxy − sx·sy/m) / m`         |
| `rad()`     | `sqrt(xx + yy)`               |
| `det()`     | `4(xx·yy − xy²) / (xx + yy)²` |

`centerX()` and `centerY()` give the center of mass; `xx`, `xy` and `yy` (also written `I_xx`, `I_xy` and `I_yy`) are the entries of the 2×2 covariance matrix of the mass distribution; `rad()` is the RMS distance of the points from the center of mass. The normalized anisotropy score `det()` is defined in [The `det` score](#the-det-score).

Two useful reference cases:

- a uniform straight segment of length `L` has `I_xx = L²/12` (when horizontal) and `I_yy = I_xy = 0`, so `det = 0` and `rad = L/√12`;
- a circle of radius `R` sampled uniformly on its circumference has `I_xx = I_yy = R²/2` and `I_xy = 0`, so `det = 1` and `rad = R`.

### The `det` score

`det()` summarizes the anisotropy of the mass distribution.

- **Input:** the covariance entries `I_xx`, `I_xy` and `I_yy`.
- **Output:** a dimensionless score `D`; mathematically `D ∈ [0, 1]`.

| Output      | Meaning                                 |
| ----------- | --------------------------------------- |
| `D = 0`     | All mass lies on a line                 |
| `0 < D < 1` | Partially anisotropic                   |
| `D = 1`     | Isotropic distribution (perfect circle) |

The score is consumed at three places:

| Use               | Condition                               | Consequence                                                            |
| ----------------- | --------------------------------------- | ---------------------------------------------------------------------- |
| Segment linearity | `D < SEGMENT_MAX_DET` (0.045)           | The point range is accepted as a straight segment by `findPolygonal()` |
| Line test         | `n == 1` and `D < LINE_MAX_DET` (0.015) | The stroke is emitted as a line                                        |
| Circle gate       | `D > CIRCLE_MIN_DET` (0.95)             | The stroke proceeds to the circle score test                           |

`SEGMENT_MAX_DET` applies per segment during segmentation. `LINE_MAX_DET` applies only when
the stroke produced exactly one piece; `CIRCLE_MIN_DET` applies to the whole stroke when the
polygon tests do not return a shape.

Mathematically the score is confined to `[0, 1]`. Round-off in the centered moments can push
the computed value slightly outside that interval; see the TODO in `Inertia::det()`.

The derivation, including the eigenvalue form and the proof of the `[0, 1]` bounds, is in
[DetScore.md](DetScore.md).

### Direction of the principal axis

`RecoSegment::calcSegmentGeometry()` computes

$$
\theta = \frac{1}{2}\operatorname{atan2}(2I_{xy},\, I_{xx}-I_{yy}).
$$

Rotating the axes by $\theta$ diagonalizes $\Sigma$, so $\theta$ is the direction of the
principal (major) axis of the mass distribution:

| Distribution                    | $I_{xx}$ vs $I_{yy}$    | $I_{xy}$ | $\theta$                  |
| ------------------------------- | ----------------------- | -------- | ------------------------- |
| Horizontal line                 | $I_{xx} > 0,\ I_{yy}=0$ | $0$      | $0$                       |
| Line $y=x$                      | $I_{xx}=I_{yy}$         | $>0$     | $\pi/4$                   |
| Line $y=-x$                     | $I_{xx}=I_{yy}$         | $<0$     | $-\pi/4$                  |
| Isotropic distribution (circle) | $I_{xx}=I_{yy}$         | $0$      | undefined (any direction) |

For a circle the angle is not meaningful (the formula returns `0`) and the circle path does not use it.

### Worked example

Consider four collinear points `(0,0)`, `(1,0)`, `(2,0)`, `(3,0)`. Every segment has
length `1`, so each contributes `dm = 1`:

| Field        | Value           |
| ------------ | --------------- |
| `mass`       | `3`             |
| `sx`         | `0 + 1 + 2 = 3` |
| `sy`         | `0`             |
| `sxx`        | `0 + 1 + 4 = 5` |
| `syy`, `sxy` | `0`             |

The derived values are:

- `centerX = 3/3 = 1` (the true midpoint is `1.5`; the difference is the left-endpoint
  sampling bias described above, here half the point spacing);
- `I_xx = (5 − 3²/3)/3 = 2/3`, and `I_yy = I_xy = 0`;
- `rad = sqrt(2/3) ≈ 0.816`;
- `det = 0`, so the stroke is a line;
- `angle = 0`, so it is horizontal.

### Examples

In the two line figures the black line is the principal-axis fit, not a recognition
decision. All values are rounded from the figures. The figures name `det`, `rad` and
`angle` as $D_{et}$, $R_{ad}$ and $h$.

1. Points on a horizontal line:

   <p align="center">
     <img src="readme/SR1.png" alt="SR_Line">
   </p>
   <p align="center">
     <span style="color: #888888;"><em>Figure SR1</em>: Points on a horizontal line.</span>
   </p>

   - $I_{xx}=2$, $I_{yy}=0$, $I_{xy}=0$, so $D_{et}=0$ and $h=0$.
   - $R_{ad}=\sqrt{2}\approx1.414$ is the RMS spread along the line; it is neither zero nor a circle radius.
   - The computed center of mass is at `x = 1`; the true midpoint is `1.5`, the difference being the left-endpoint sampling bias described above.

2. Points loosely aligned along $y=-x$:

   <p align="center">
     <img src="readme/SR2.png" alt="SR_Line">
   </p>
   <p align="center">
     <span style="color: #888888;"><em>Figure SR2</em>: A loosely aligned set of points along the y = -x line.</span>
   </p>

   - $I_{xx}\approx16.89$, $I_{yy}\approx10.65$, $I_{xy}\approx-13.18$, so $D_{et}\approx0.032$ and $h\approx-0.669$ rad (slope $\tan h\approx-0.791$).
   - $R_{ad}\approx5.247$.
   - $D_{et}$ is below `SEGMENT_MAX_DET` (0.045) but above `LINE_MAX_DET` (0.015), so it is
     not emitted as a line. It is far below `CIRCLE_MIN_DET` (0.95), so it is not a circle either.

3. Points on a circle of radius 1:

   <p align="center">
     <img src="readme/SR3_circle.png" alt="SR_Circle">
   </p>
   <p align="center">
     <span style="color: #888888;"><em>Figure SR3</em>: A circle of radius 1 sampled at 12 points.</span>
   </p>

   - $I_{xx}\approx0.471$, $I_{yy}\approx0.521$, $I_{xy}\approx-0.043$, so $D_{et}\approx0.990$.
   - $R_{ad}\approx0.996$, close to the circle radius $R=1$.
   - The computed center of mass is approximately $(0.628, 0.595)$ while the true center is $(0.55, 0.55)$; the offset comes from the uneven angular spacing of the sampled points.
   - $D_{et}$ is above `CIRCLE_MIN_DET` (0.95), so the circle gate passes; the separate score test then decides whether a circle is emitted.

The three figures cover the regimes used by the pipeline: $D_{et}=0$ (line), $D_{et}\approx0.032$ (neither line nor circle), and $D_{et}\approx0.99$ (circle candidate).

### Where each quantity is used

The quantities defined above are consumed as follows:

| Quantity      | Consumed by                                                                 | Effect                                                  |
| ------------- | --------------------------------------------------------------------------- | ------------------------------------------------------- |
| `det`         | `findPolygonal()`, `optimizePolygonal()`, the line test and the circle test | Segmentation granularity and line/circle acceptance     |
| `angle` (`h`) | Line snapping, rectangle angle averaging, `calcEdgeIsect()`                 | Orientation of the output shape                         |
| `rad`         | `CircleRecognizer` (score and synthetic circle), `RecoSegment::radius`      | Circle size and triangle/rectangle vertex-gap tolerance |

## Segmentation

`findPolygonal()` splits a point range into straight pieces. It works on the index
range `[start, finish]` and returns

- the number of pieces `n`,
- the shared break indices in `brk[]` (`brk[0] = start`, `brk[n] = finish`),
- one `Inertia` per piece in `ss[]`.

A return value of `0` means the range could not be split into acceptable straight pieces. The initial call covers the whole stroke.

### Seeding a straight piece

`findPolygonal()` does not fit all sides at once. It first finds one sufficiently
straight piece, grows it, and then recurses on the points before and after it.

`nsides` is the maximum number of pieces the current call may return. The top-level
call always passes `MAX_POLYGON_SIDES` (4), which is also the largest useful value for
the current shape set (triangle and rectangle). Recursive calls pass a smaller
remaining budget.

If `finish - start < 5` (at most five points), the range is too short to split into a
polygon, so `nsides` is set to `1` and the whole range is tested as a single piece.

Otherwise the range is divided into `nsides` contiguous chunks with nearly equal point
counts. For `k = 0, 1, …, nsides - 1`, chunk `k` spans the inclusive indices

$$
i_1 = start + \left\lfloor \frac{k \cdot (finish-start)}{nsides} \right\rfloor,\qquad
i_2 = start + \left\lfloor \frac{(k+1) \cdot (finish-start)}{nsides} \right\rfloor .
$$

The chunks share their boundary points. For example, `start = 0`, `finish = 99` and
`nsides = 4` give `[0, 24]`, `[24, 49]`, `[49, 74]` and `[74, 99]`.

`Inertia::calc()` and `det()` are evaluated for each chunk in order. The first chunk
with `det < SEGMENT_MAX_DET` (0.045) becomes the seed. This scan is deliberately cheap:
it stops at the first acceptable chunk instead of choosing the straightest one. If no
chunk qualifies, the call returns `0`.

The seed is only a starting point. The next step grows it across chunk boundaries into
the piece that is actually stored.

### Growing the seed

The seed is extended left and right one point at a time. For each side, a copy of the
current `Inertia` is updated with `increase()` and its `det()` is evaluated. The side
with the smaller score is accepted if that score is still below `SEGMENT_MAX_DET`.
When a side reaches the edge of the range its candidate score is set to `1.0`, so the
other side is preferred. Growth stops when neither side can be extended below the
threshold, or when the two candidate scores tie.

### Recursing on the remainder

The accepted piece `[i1, i2]` is stored, and the remaining points are segmented
recursively with the remaining side budget:

- the left remainder `[start, i1]` gets `nsides - 1` sides if `i2 == finish`, and
  `nsides - 2` otherwise;
- the right remainder `[i2, finish]` gets `nsides - n1 - 1` sides, where `n1` is the
  number of pieces found on the left.

If either recursive call returns `0`, the whole call fails. Because the break indices
are shared, adjacent pieces meet at `pt[i1]` and `pt[i2]`.

### Refining breakpoints

`optimizePolygonal()` keeps the number of pieces but moves the internal breakpoints to
reduce the total non-straightness. For a break `i` it evaluates

```
cost = det(ss[i - 1])² + det(ss[i])²
```

It first tries shifting the break one point left; if that did not improve the cost, it
tries shifting it one point right. A move is kept while it lowers the cost and the
break remains between its neighbours. The adjacent `Inertia` objects are updated
incrementally with `increase(..., -1)` / `increase(..., +1)` rather than recomputed.

`SEGMENT_MAX_DET` applies per piece during segmentation. `LINE_MAX_DET` applies only when
the stroke produced exactly one piece. `CIRCLE_MIN_DET` applies to the whole stroke whenever
the polygon path returns no shape. If `findPolygonal()` fails, or if segmentation succeeds
but no triangle, rectangle or line test matches, the recognizer falls through to the circle
test.

## Shape assembly

Triangles and rectangles are assembled from the `RecoSegment` descriptions, not from the
raw points.

### Segment geometry

`calcSegmentGeometry()` fills one `RecoSegment` from the `Inertia` of a piece:

| Field                | Definition                                             |
| -------------------- | ------------------------------------------------------ |
| `xcenter`, `ycenter` | Center of mass, `centerX()` / `centerY()`              |
| `angle`              | Principal-axis angle `θ = ½·atan2(2I_xy, I_xx − I_yy)` |
| `radius`             | `√3·rad() = sqrt(3(I_xx + I_yy))`                      |
| `x1,y1` / `x2,y2`    | Endpoints of the result along the principal axis       |

The endpoints are the extreme projections of the piece's points onto the axis, so off-axis
noise does not widen the result. `radius` is only a length scale for the vertex gaps below:
for an evenly sampled straight piece of length `L`, `radius = √3·rad = L/2`.

### Queue and orientation

Recognized pieces go into `queue`, which holds `MAX_POLYGON_SIDES + 1` (5) entries.
`tryTriangle()` reads the last 3 and `tryRectangle()` the last 4; both require the oldest of
those to satisfy `startpt == 0`, so the shape must cover the whole stroke. Before appending,
older entries are dropped so that at most `MAX_POLYGON_SIDES` are kept.

The endpoints have no inherent direction, so `reversed` makes every segment point towards
the next one before a test:

- triangle: reverse when `(x1,y1)` is closer to the next segment than `(x2,y2)`;
- rectangle: reverse when `((x2,y2) − (x1,y1))·(c2 − c1) < 0`, where `c1` and `c2` are the
  segment centers.

### Triangle test

`tryTriangle()` orients the segments and checks the three vertex gaps, including the closing
one. A gap above `TRIANGLE_LINEAR_TOLERANCE · (r1.radius + r2.radius)` rejects the triangle.
The output vertices are the intersections of the infinite lines through consecutive segment
centers (`calcEdgeIsect()`), with the first vertex repeated to close the stroke.

### Rectangle test

`tryRectangle()` requires adjacent side angles within `RECTANGLE_ANGLE_TOLERANCE` (15°) of
`π/2`, orients the segments, and applies the same gap test with
`RECTANGLE_LINEAR_TOLERANCE` (0.20). It then averages the four side angles,

$$
\theta_{avg} = \frac{1}{4}\sum_{i=0}^{3}\left(\theta_i \pm (i+1)\frac{\pi}{2}\right),
$$

where the sign is `+` when `θ_(i+1) > θ_i`. `θ_avg` is snapped to `0` or `π/2` within
`SLANT_TOLERANCE` (5°), and the corners are the intersections of the lines at angles
`θ_avg + i·π/2`. Side lengths and aspect ratio are not checked.

## Line and circle

When no triangle or rectangle matches, the stroke can still become a line or a circle. Both
outputs are new `Stroke`s that copy the style of the original.

### Line

A single piece with `det < LINE_MAX_DET` (0.015) becomes a two-point line. Lines within
`SLANT_TOLERANCE` of horizontal or vertical are snapped to `angle = 0` or `±π/2` through the
center of mass. Otherwise the fitted chord is used, unless the last point of the stroke is
more than `sqrt(LINE_POINT_DIST2_THRESHOLD)` (≈ 3.87 document units) from it; then the raw
first and last points are kept.

### Circle

`CircleRecognizer::recognize()` computes an `Inertia` over the whole stroke and requires
`det > CIRCLE_MIN_DET` (0.95). It then scores the stroke by the mass-weighted mean radial
error

$$
score = \frac{1}{m \cdot rad}\sum_i dm_i \left|\, |p_i - c| - rad \,\right|,
$$

where `m` is the stroke mass (its arc length), `dm_i` the length of segment `i`, `c` the
center of mass and `rad` the RMS radius. The stroke is accepted when
`score < CIRCLE_MAX_SCORE` (0.10); the output is a synthetic circle of radius `rad` around
`c` with at least 24 points. A perfect circle scores `0`.

## Limitations and extensions

- **Single stroke.** Multi-stroke assembly is dormant; the recognizer is rebuilt for each
  released stroke.
- **Fixed shape set.** Only line, triangle, rectangle and circle are emitted. The arrow and
  closed-polygon heuristics were removed in commit `5494bd0`; `POLYGON_LINEAR_TOLERANCE` is
  left over from them.
- **Heuristic segmentation.** `findPolygonal()` seeds from the first straight chunk, grows it
  greedily, and only refines breakpoints locally; it does not search for the best ones.
- **Sampling bias.** The moments use the left endpoint of each segment, so the center of mass
  shifts by roughly half the point spacing (see [Sampling note](#sampling-note)).
- **Round-off.** `det()` can fall slightly outside `[0, 1]` for coordinates far from the
  origin; see the TODO in `Inertia::det()`.
- **No degeneracy guard.** `calcEdgeIsect()` divides by `sin(θ2 − θ1)`; nearly parallel
  segments produce an ill-conditioned vertex.
- **Breakpoint drift.** `optimizePolygonal()` updates the two adjacent pieces incrementally.
  A left move calls `increase()` with `(pt[b - 1], pt[b - 2])` instead of `(pt[b - 1], pt[b])`,
  where `b = breaks[i]`, so the transferred mass has the previous segment's length and the
  `Inertia` values drift from their actual point ranges. Right moves use the correct segment.

`ShapeRecognizer::recognizePatterns()` is the only entry point, so a different model can be
substituted behind the same interface.

## Thresholds

All constants live in `ShapeRecognizerConfig.h`.

| Constant                     | Value | Role                                                      |
| ---------------------------- | ----- | --------------------------------------------------------- |
| `MAX_POLYGON_SIDES`          | 4     | Maximum number of pieces per segmentation                 |
| `SEGMENT_MAX_DET`            | 0.045 | Maximum `det` for one piece during segmentation           |
| `LINE_MAX_DET`               | 0.015 | Maximum `det` for a single-piece stroke to become a line  |
| `CIRCLE_MIN_DET`             | 0.95  | Minimum `det` for the circle gate                         |
| `CIRCLE_MAX_SCORE`           | 0.10  | Maximum circle score                                      |
| `TRIANGLE_LINEAR_TOLERANCE`  | 0.30  | Maximum vertex gap, relative to `r1.radius + r2.radius`   |
| `RECTANGLE_LINEAR_TOLERANCE` | 0.20  | Same, for rectangles                                      |
| `RECTANGLE_ANGLE_TOLERANCE`  | 15°   | Maximum deviation of adjacent side angles from `π/2`      |
| `SLANT_TOLERANCE`            | 5°    | Snapping of lines and rectangles to horizontal/vertical   |
| `LINE_POINT_DIST2_THRESHOLD` | 15    | Squared distance gate for using the fitted line endpoints |
| `POLYGON_LINEAR_TOLERANCE`   | 0.20  | Unused; from the retired closed-polygon test              |
