# Derivation of the `det` score

This note derives the score computed by `Inertia::det()` from the second moments `I_xx`, `I_xy` and `I_yy`. For the pipeline-level meaning of the score, see the [Shape Recognizer README](README.md#the-det-score).

## Covariance matrix

The second central moments form the real symmetric matrix

$$
\Sigma = \begin{pmatrix} I_{xx} & I_{xy} \\ I_{xy} & I_{yy} \end{pmatrix}.
$$

## Eigenvalues, trace and determinant

A real symmetric matrix has real eigenvalues. Its characteristic polynomial is

$$
p(\lambda) = \det(\lambda I-\Sigma)
           = \lambda^2 - (\operatorname{tr}\Sigma)\lambda + \det\Sigma.
$$

By Vieta's formulas, the sum of the eigenvalues equals the trace, and the product of the eigenvalues, counted with algebraic multiplicity, equals the determinant:

$$
\lambda_1+\lambda_2 = \operatorname{tr}\Sigma = I_{xx}+I_{yy}, \qquad
\lambda_1\lambda_2 = \det\Sigma = I_{xx}I_{yy}-I_{xy}^{2}.
$$

Solving the characteristic polynomial also gives the eigenvalues directly from the moments:

$$
\lambda_{1,2} = \frac{I_{xx}+I_{yy} \pm \sqrt{(I_{xx}-I_{yy})^2 + 4I_{xy}^{2}}}{2}.
$$

## Score and normalization

For positive trace, `Inertia::det()` computes the scale-free ratio

$$
D = \frac{4\det\Sigma}{(\operatorname{tr}\Sigma)^2}
  = \frac{4\lambda_1\lambda_2}{(\lambda_1+\lambda_2)^2}.
$$

Writing the arithmetic and geometric means of the eigenvalues as

$$
\operatorname{AM} = \frac{\lambda_1+\lambda_2}{2}, \qquad
\operatorname{GM} = \sqrt{\lambda_1\lambda_2},
$$

the same expression becomes

$$
D = \left(\frac{\operatorname{GM}}{\operatorname{AM}}\right)^2
  = 1 - \left(\frac{\lambda_1-\lambda_2}{\lambda_1+\lambda_2}\right)^2.
$$

Thus `det()` is the squared ratio of the geometric and arithmetic means of the eigenvalues, which is what makes the normalization by $(\operatorname{tr}\Sigma)^2$ natural: it removes the scale of the distribution and leaves only the relative spread between the axes.

Despite its name, `det()` is not the determinant of $\Sigma$: it is the determinant normalized by the square of the trace. Uniformly scaling the stroke scales both eigenvalues by the same factor, so this ratio is unchanged.

## Range

Because $\Sigma$ is positive semi-definite, $\lambda_1,\lambda_2 \ge 0$. When the trace is positive, $\operatorname{AM}>0$, and the AM-GM inequality gives $0 \le \operatorname{GM}/\operatorname{AM} \le 1$. Therefore, in exact arithmetic, $D \in [0,1]$.

`Inertia::det()` returns `0` when the accumulated mass or the trace is not positive. Otherwise the computed value can fall slightly outside `[0,1]` because the centered moments lose precision when the point range is small compared to its distance from the origin; see the TODO in `Inertia::det()`.

## Interpretation

- For positive trace, $D = 0$ if and only if $\lambda_1\lambda_2 = 0$: one eigenvalue vanishes, so the covariance has rank one and the modeled mass lies on a line through its center. If the trace is zero, the implementation also returns $0$, but the distribution is degenerate and has no defined principal direction.
- $D = 1$ if and only if $\lambda_1 = \lambda_2$ with $\lambda_1+\lambda_2>0$: $\Sigma$ is a scalar multiple of the identity, and the distribution is isotropic.
- $0 < D < 1$: the normalized difference $|\lambda_1-\lambda_2|/(\lambda_1+\lambda_2)$ measures the relative spread between the principal axes; $D$ is one minus the square of this quantity.
