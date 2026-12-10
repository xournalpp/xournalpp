# Shape Recognizer

This directory contains Xournal++'s classic geometric shape recognizer. It turns a
freehand stroke into a line, triangle, rectangle or circle, and is used by the
*Shape Recognizer* drawing tool.

The model is pure geometry. It was originally written in `C` for Xournal and later
ported to C++. This document explains how it works, so that it can be maintained,
tuned, and eventually enhanced or replaced (for example by a machine-learning model).

> ⚠️ This is a work in progress, not a final specification. If you find an error or
> can improve the mathematical explanation, please open an issue or a PR.

The graphs referenced below were made with [Desmos](https://www.desmos.com/calculator).
Desmos does not support importing/exporting graphs, so links are provided instead:
- [SR_Line](https://www.desmos.com/calculator/rp3ygo3ccf)
- [SR_Circle](https://www.desmos.com/calculator/uhao4lbwxc)

## Contents
- [Overview](#overview)
- [Pipeline at a glance](#pipeline-at-a-glance)
- [Inertia](#inertia)

## Overview

### Where it runs

The recognizer is invoked when the user releases the pen while the
*Shape Recognizer* tool is selected:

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

| File | Responsibility |
| --- | --- |
| `ShapeRecognizer.{h,cpp}` | Orchestrates the pipeline: segmentation, shape tests, output strokes |
| `Inertia.{h,cpp}` | Accumulates arc-length-weighted moments of a set of points |
| `RecoSegment.{h,cpp}` | Geometry of one recognized straight segment (center, angle, endpoints) |
| `CircleRecognizer.{h,cpp}` | Circle test and synthetic circle construction |
| `ShapeRecognizerConfig.h` | All thresholds and the `RDEBUG` logging macro |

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
2. **Refine the breakpoints** with `optimizePolygonal()`, which minimizes the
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
> *same* stroke. The multi-stroke assembly implied by the queue design is dormant.

## Inertia

This class `Inertia` in `Inertia.{h, cpp}` utilizes the scientific connection between the covariance matrix in statistics and the moment of inertia in physics.
### 1. $I_{xx}$, $I_{yy}$ Variance in $x$ and $y$ (Moment of Inertia Around Axes):
- Found in `Inertia::xx()` and `Inertia::yy()` respectively.
- The formula for the moment of inertia along the $x$-axis is
$$
I_{xx}​=\frac{1}{m}\cdot (∑m_i\cdot x_i^2​−\frac{(∑m_i\cdot x_i​)^2​}{m}) \\
$$
- The formula for the moment of inertia along the $y$-axis is
$$
I_{yy}​=\frac{1}{m}\cdot (∑m_i\cdot y_i^2​−\frac{(∑m_i\cdot y_i​)^2​}{m})
$$

#### Key Components:

##### Variance Terms $(∑m_i\cdot x_i^2​)$​ and $(∑m_i\cdot y_i^2)​$:

  * These terms measure the weighted squared distances of the points from the origin component-wise (along the $x$ and $y$ axes).
  * They represent how "spread out" the points are along each axis.


##### Centering Term $(\frac{(∑m_i\cdot x_i​)^2​}{m})$ and $(\frac{(∑m_i\cdot y_i​)^2​}{m})$:
  * This corrects for the mass-weighted mean (center of mass), ensuring the moment is relative to the center of mass instead of the origin.
  * Without this term, the formula would represent the moment of inertia relative to the global origin `Point(0,0)`.
  * When the points are centered around a point like the center of a circle, the centering term ensures that the moment of inertia is normalized and scale invariant.

### 2. $I_{xy}$ Covariance in $x$ and $y$:
- Found in `Inertia::xy()`.
- The formula for the moment of inertia around the $x$ and $y$ axes is:

$$I_{xy}​=\frac{1}{m}\cdot (∑m_i\cdot x_i\cdot y_i​−\frac{(∑m_i\cdot x_i​)\cdot(∑m_i\cdot y_i​)}{m})$$

#### Key Components:
##### Covariance Term $(∑m_i\cdot x_i\cdot y_i​)$:
* This term measures the joint variability between the $x$ and $y$ components of the points.
##### Centering Term $(\frac{(∑m_i\cdot x_i​)\cdot(∑m_i\cdot y_i​)}{m})$:
* Ensures that the covariance is measured relative to the center of mass, not the global origin.

Positive covariance means $x$ and $y$ vary together, negative covariance indicates inverse variation, and zero covariance means no relationship between $x$ and $y$ components.

##### Significance of Value:
* $I_{xy} > 0$: Points cluster along a positively sloped diagonal (e.g., from bottom-left to top-right).
* $I_{xy}<0$: Points cluster along a negatively sloped diagonal (e.g., from top-left to bottom-right).
* $I_{xy}=0$: Points are either symmetric (e.g., circular) or aligned purely along one axis.


<!-- Some Examples -->
#### Examples:
1) Effect of spreading the points along the $x$-axis:
   <p align="center">
    <img src="readme/SR1.png" alt="SR_Line">
 </p>
  <p align="center">
    <span style="color: #888888;"><em>Figure SR1</em>: A compact, perfect horizontal line.</span>
 </p>

  - $I_{xx}$ increases as the points spread out along the $x$-axis, while $I_{yy}$ remains zero as the points are aligned perfectly along the $x$-axis.
  - $I_{xy}$ remains zero as the points are aligned along the $x$-axis and there is zero covariance between $x$ and $y$.
  - The center of weight is the real one, not the origin `Point(0,0)` (with some steady state error as the last point doesn't have weight by design), because of the centering term.
  - $Rad = 4.28$ is the root-mean-square distance of the points from the weight center (`rad = sqrt(I_xx + I_yy)`). For a straight line it only measures how far the points spread along the line, so it is **not** expected to be zero and it is **not** a circle radius here.
  - $h = 0$ is the recognized direction of the line (the principal axis derived from $I_{xx}$, $I_{yy}$ and $I_{xy}$), drawn as the black line.
2) Effect of spreading the points along the $y = -x$ line:
  <p align="center">
    <img src="readme/SR2.png" alt="SR_Line">
 </p>
  <p align="center">
    <span style="color: #888888;"><em>Figure SR2</em>: A loosely aligned set of points along the y = -x line.</span>
  </p>

 - $I_{xx}$ and $I_{yy}$ increase as the points spread out along both of $x$ and $y$ axes.
  - $I_{xy}$ increases as the points spread out along both of $x$ and $y$ axes, and the covariance between $x$ and $y$ is negative.
  - h is the recognized direction (angle, in radians) of the line (demonstrated in the figure by the Black line), which is approximately $-0.68$ in this case.

#### Role of `det`, `angle` and `rad`

The three derived quantities are not interchangeable; only `det` is used to choose
between shape classes.

| Quantity | Meaning | Used for |
| --- | --- | --- |
| `det` | Normalized anisotropy: `0` for a line, `1` for an isotropic distribution | Shape classification. A single-segment stroke is a line if `det < LINE_MAX_DET`; the circle path requires `det > CIRCLE_MIN_DET`. |
| `angle` (`h`) | Direction of the principal axis | Orientation. Snapping nearly horizontal/vertical lines (`SLANT_TOLERANCE`) and averaging rectangle angles. |
| `rad` | RMS distance of the points from the center of mass | Scale only. Circle radius and score normalization, and (as `sqrt(3) * rad`) the triangle/rectangle vertex-gap scale. |

`det` is scale-invariant, so a straight stroke is classified as a line regardless of
its size or `rad`. `rad` enters the decision only after `det` has selected the circle
path.
