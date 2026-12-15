// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#include "Vector.h"
#include <tesselator.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <sstream>

namespace openq4::ui {
static_assert(sizeof(TESSreal) == sizeof(double), "Refresh libtess2 with Meson subprojects update --reset libtess2; openQ4 requires the precision patch");
namespace {
constexpr double Pi = 3.14159265358979323846;
VectorPoint operator+(VectorPoint a, VectorPoint b) { return {a.x+b.x,a.y+b.y}; }
VectorPoint operator-(VectorPoint a, VectorPoint b) { return {a.x-b.x,a.y-b.y}; }
VectorPoint operator*(VectorPoint a, double b) { return {a.x*b,a.y*b}; }
double Dot(VectorPoint a, VectorPoint b) { return a.x*b.x+a.y*b.y; }
double Cross(VectorPoint a, VectorPoint b) { return a.x*b.y-a.y*b.x; }
double Length(VectorPoint a) { return std::sqrt(a.x*a.x+a.y*a.y); }
VectorPoint Unit(VectorPoint a) { const double length = Length(a); return length > 1e-12 ? a*(1/length) : VectorPoint{}; }
VectorPoint Normal(VectorPoint a) { return {-a.y,a.x}; }
bool Finite(VectorPoint p) { return std::isfinite(p.x) && std::isfinite(p.y); }
double SegmentDistanceSq(VectorPoint p, VectorPoint a, VectorPoint b) {
	const auto segment = b-a;
	const double length2 = Dot(segment,segment);
	const double t = length2 > 1e-24 ? std::clamp(Dot(p-a,segment)/length2,0.0,1.0) : 0;
	const auto d = p-(a+segment*t);
	return Dot(d,d);
}
struct Failure { std::string message; };
void Require(bool condition, const char* message) { if (!condition) throw Failure{message}; }
struct Contour { std::vector<VectorPoint> points; bool closed = false, drawn = false; };
using Contours = std::vector<Contour>;
class Flatten {
public:
	explicit Flatten(const VectorOptions& options) : options(options) {}
	Contours Run(const VectorPath& path) {
		Require(!path.commands.empty(),"path has no commands");
		for (const auto& command : path.commands) {
			auto point = [&](unsigned i) {
				const auto p = command.points[i].Resolve(options.widthDp,options.heightDp);
				Require(Finite(p) && Finite(options.transform.Apply(p)),"non-finite path coordinate or transform");
				return p;
			};
			if (command.op == PathOperation::Move) {
				contours.emplace_back();
				Append(point(0));
				current = start = point(0);
				continue;
			}
			Require(!contours.empty(),"path must begin with move");
			if (command.op == PathOperation::Close) {
				contours.back().closed = true;
				current = start;
				continue;
			}
			// A segment following close begins a new subpath at the closed start.
			if (contours.back().closed) { contours.emplace_back(); Append(current); start = current; }
			contours.back().drawn = true;
			if (command.op == PathOperation::Line) { current = point(0); Append(current); }
			else if (command.op == PathOperation::Quadratic) {
				const auto control = point(0), end = point(1);
				const auto b = current+(control-current)*(2.0/3), c = end+(control-end)*(2.0/3);
				Curve(current,b,c,end,options.transform.Apply(current),options.transform.Apply(end),0);
				current = end;
			} else if (command.op == PathOperation::Cubic) {
				const auto end = point(2);
				Curve(current,point(0),point(1),end,options.transform.Apply(current),options.transform.Apply(end),0); current = end;
			} else throw Failure{"unknown path command"};
		}
		for (auto& contour : contours) if (contour.closed && contour.points.size() > 1 && Length(contour.points.front()-contour.points.back()) < 1e-10) {
			contour.points.pop_back();
		}
		return std::move(contours);
	}
private:
	void Append(VectorPoint p) {
		auto& points = contours.back().points;
		if (!points.empty() && Length(points.back()-p) < 1e-10) return;
		Require(++count <= options.maximumVertices,"adaptive path exceeds vertex budget");
		points.push_back(p);
	}
	void Curve(VectorPoint a, VectorPoint b, VectorPoint c, VectorPoint d, VectorPoint pa, VectorPoint pd, unsigned depth) {
		const auto pb = options.transform.Apply(b), pc = options.transform.Apply(c);
		const double tolSq = options.tolerancePixels * options.tolerancePixels;
		if (std::max(SegmentDistanceSq(pb,pa,pd),SegmentDistanceSq(pc,pa,pd)) <= tolSq) { Append(d); return; }
		Require(depth < 24,"curve exceeds adaptive subdivision depth");
		const auto ab = (a+b)*.5, bc = (b+c)*.5, cd = (c+d)*.5;
		const auto abc = (ab+bc)*.5, bcd = (bc+cd)*.5, middle = (abc+bcd)*.5;
		const auto pm = options.transform.Apply(middle);
		Curve(a,ab,abc,middle,pa,pm,depth+1); Curve(middle,bcd,cd,d,pm,pd,depth+1);
	}
	const VectorOptions& options;
	Contours contours;
	VectorPoint current, start;
	size_t count = 0;
};

// Bound tessellator allocations, including intersecting-contour work meshes.
struct AllocationBudget { size_t used = 0; static constexpr size_t limit = 64*1024*1024; };
// MSVC's max_align_t is only 8-byte aligned, while the tessellator's jmp_buf
// needs 16. Explicit aligned allocation also covers platforms whose ordinary
// allocation alignment is less than 16; the header preserves payload alignment.
struct alignas(16) alignas(std::max_align_t) Allocation { size_t bytes; };
void* Allocate(void* user, unsigned int bytes) {
	auto& budget = *static_cast<AllocationBudget*>(user);
	const size_t total = sizeof(Allocation)+bytes;
	if (total > budget.limit-budget.used) return nullptr;
	auto* allocation = static_cast<Allocation*>(::operator new(total,std::align_val_t{alignof(Allocation)},std::nothrow));
	if (!allocation) return nullptr;
	allocation->bytes = bytes; budget.used += total;
	return allocation+1;
}
void Deallocate(void* user, void* pointer) {
	if (!pointer) return;
	auto* allocation = static_cast<Allocation*>(pointer)-1;
	static_cast<AllocationBudget*>(user)->used -= sizeof(Allocation)+allocation->bytes;
	::operator delete(allocation,std::align_val_t{alignof(Allocation)});
}
void* Reallocate(void* user, void* pointer, unsigned int bytes) {
	if (!pointer) return Allocate(user,bytes);
	void* next = Allocate(user,bytes);
	if (next) {
		std::memcpy(next,pointer,std::min<size_t>(bytes,(static_cast<Allocation*>(pointer)-1)->bytes));
		Deallocate(user,pointer);
	}
	return next;
}
double SignedArea(const std::vector<VectorPoint>& points) {
	double area = 0;
	for (size_t i = 0; i < points.size(); ++i) area += Cross(points[i],points[(i+1)%points.size()]);
	return area*.5;
}
void AddPolygon(Contours& result, std::vector<VectorPoint> points, size_t& count, const VectorOptions& options) {
	if (points.size() < 3 || std::abs(SignedArea(points)) < 1e-18) return;
	if (SignedArea(points) < 0) std::reverse(points.begin(),points.end());
	count += points.size();
	Require(count <= options.maximumVertices,"stroke outline exceeds vertex budget");
	result.push_back({std::move(points),true,true});
}
unsigned ArcSteps(double radiusPixels, double angle, const VectorOptions& options) {
	if (radiusPixels <= options.tolerancePixels) return 1;
	const double step = 2*std::acos(std::clamp(1-options.tolerancePixels/radiusPixels,-1.0,1.0));
	const double count = std::ceil(std::abs(angle)/std::max(step,1e-9));
	Require(count <= options.maximumVertices,"round stroke exceeds vertex budget");
	return std::max(1u,static_cast<unsigned>(count));
}
Contours StrokeContours(const Contours& lines, const VectorStroke& stroke, const VectorOptions& options) {
	Contours result;
	size_t count = 0;
	const double maximumScale = options.transform.MaximumScale();
	const double minimumScale = std::abs(options.transform.a*options.transform.d-options.transform.b*options.transform.c)/maximumScale;
	const double half = .5*std::max(stroke.widthDp,stroke.minimumPixels/minimumScale);
	if (half <= 0) return result;
	auto circle = [&](VectorPoint p) {
		const unsigned steps = std::max(8u,ArcSteps(half*maximumScale,2*Pi,options));
		std::vector<VectorPoint> points;
		for (unsigned i = 0; i < steps; ++i) { const double angle = i*(2*Pi/steps); points.push_back(p+VectorPoint{std::cos(angle),std::sin(angle)}*half); }
		AddPolygon(result,std::move(points),count,options);
	};
	for (const auto& line : lines) {
		const auto& points = line.points;
		const size_t n = points.size();
		if (n == 1 && line.drawn) {
			if (stroke.cap == StrokeCap::Round) circle(points[0]);
			else if (stroke.cap == StrokeCap::Square) {
				const auto p = points[0];
				AddPolygon(result,{{p.x-half,p.y-half},{p.x+half,p.y-half},{p.x+half,p.y+half},{p.x-half,p.y+half}},count,options);
			}
			continue;
		}
		if (n < 2) continue;
		const size_t segments = line.closed ? n : n-1;
		for (size_t i = 0; i < segments; ++i) {
			auto a = points[i], b = points[(i+1)%n];
			const auto direction = Unit(b-a), normal = Normal(direction)*half;
			if (!line.closed && stroke.cap == StrokeCap::Square) {
				if (i == 0) a = a-direction*half;
				if (i+1 == segments) b = b+direction*half;
			}
			AddPolygon(result,{a+normal,a-normal,b-normal,b+normal},count,options);
		}
		for (size_t i = line.closed ? 0 : 1; i < (line.closed ? n : n-1); ++i) {
			const auto p = points[i], before = Unit(p-points[(i+n-1)%n]), after = Unit(points[(i+1)%n]-p);
			const double turn = Cross(before,after);
			if (std::abs(turn) < 1e-10) { if (Dot(before,after) < 0 && stroke.join == StrokeJoin::Round) circle(p); continue; }
			const double side = turn > 0 ? -1 : 1;
			const auto a = p+Normal(before)*(side*half), b = p+Normal(after)*(side*half);
			std::vector<VectorPoint> join{p,a};
			if (stroke.join == StrokeJoin::Round) {
				const double angle = std::atan2(turn,Dot(before,after));
				const double start = std::atan2(a.y-p.y,a.x-p.x);
				const unsigned steps = ArcSteps(half*maximumScale,angle,options);
				for (unsigned j = 1; j < steps; ++j) {
					const double t = start+angle*j/steps;
					join.push_back(p+VectorPoint{std::cos(t),std::sin(t)}*half);
				}
			} else if (stroke.join == StrokeJoin::Miter) {
				const auto miter = a+before*(Cross(b-a,after)/turn);
				if (Length(miter-p) <= half*stroke.miterLimit) join.push_back(miter);
			}
			join.push_back(b); AddPolygon(result,std::move(join),count,options);
		}
		if (!line.closed && stroke.cap == StrokeCap::Round) { circle(points.front()); circle(points.back()); }
	}
	return result;
}
VectorColour Premultiply(VectorColour colour) { return {colour.r*colour.a,colour.g*colour.a,colour.b*colour.a,colour.a}; }
VectorColour Blend(VectorColour a, VectorColour b, double t) {
	return {a.r+(b.r-a.r)*t,a.g+(b.g-a.g)*t,a.b+(b.b-a.b)*t,a.a+(b.a-a.a)*t};
}
class Paint {
public:
	Paint(const VectorPaint& source, const VectorOptions& options) : source(source), forward(options.transform) {
		Require(options.transform.Inverse(inverse),"paint transform is singular");
		from = source.from.Resolve(options.widthDp,options.heightDp);
		direction = source.to.Resolve(options.widthDp,options.heightDp)-from;
		length2 = Dot(direction,direction);
		isAxisAligned = inverse.b == 0.0 && inverse.c == 0.0;
		if (source.type == PaintType::Linear || source.type == PaintType::Diamond || CurvedGradient()) {
			Require(Finite(from) && Finite(direction) && length2 > 1e-20,"gradient endpoints coincide or are invalid");
			Require(source.stops.size() >= 2 && source.stops.front().at == 0 && source.stops.back().at == 1,"gradient requires endpoint stops at zero and one");
			radiusLength = std::sqrt(length2);
			invLength = 1.0 / radiusLength;
			invLength2 = 1.0 / length2;
			conicBaseAngle = source.type == PaintType::Conic ? std::atan2(direction.y,direction.x) : 0.0;
			stops.reserve(source.stops.size());
			double previous = -1;
			for (const auto& stop : source.stops) {
				Require(std::isfinite(stop.at) && stop.at >= 0 && stop.at <= 1 && stop.at > previous,"gradient stops must increase strictly");
				Validate(stop.colour);
				const double invSpan = previous >= 0 ? 1.0 / (stop.at - previous) : 0.0;
				stops.push_back({stop.at, invSpan, Premultiply(stop.colour)});
				previous = stop.at;
			}
			const auto sameColour = [](const VectorColour& a, const VectorColour& b) {
				return std::abs(a.r-b.r) <= 1e-12 && std::abs(a.g-b.g) <= 1e-12 &&
					std::abs(a.b-b.b) <= 1e-12 && std::abs(a.a-b.a) <= 1e-12;
			};
			lowConstStop = stops.front().at;
			for (size_t i = 1; i < stops.size() && sameColour(stops[i].premul,stops.front().premul); ++i)
				lowConstStop = stops[i].at;
			highConstStop = stops.back().at;
			for (size_t i = stops.size()-1; i > 0 && sameColour(stops[i-1].premul,stops.back().premul); --i)
				highConstStop = stops[i-1].at;
			if (source.type == PaintType::Radial && lowConstStop < highConstStop) {
				double maxRadialSlope = 0.0;
				for (size_t i = 1; i < stops.size(); ++i) {
					const auto& a = stops[i-1]; const auto& b = stops[i];
					const double dc = std::max({std::abs(b.premul.r-a.premul.r),std::abs(b.premul.g-a.premul.g),
						std::abs(b.premul.b-a.premul.b),std::abs(b.premul.a-a.premul.a)});
					if (dc > 0.0) maxRadialSlope = std::max(maxRadialSlope, dc * b.invSpan * b.at);
				}
				// Sagitta error along a chord of angular span dTheta is t*(1 - cos(dTheta/2)) <= t*dTheta^2/8.
				// Bounding maxRadialSlope * dTheta^2 / 8 <= 0.5 / 255 gives sub-LSB accuracy everywhere.
				const double required = maxRadialSlope > 0.0
					? (2.0 * Pi) / std::sqrt(4.0 / (255.0 * maxRadialSlope))
					: 32.0;
				if (required <= 256.0) {
					const unsigned rounded = std::max(32u, ((static_cast<unsigned>(std::ceil(required)) + 3u) / 4u) * 4u);
					radialSectors = std::min(256u, rounded);
					usePolarRadial = true;
				}
			}
		} else {
			Validate(source.colour);
			solidPremul = Premultiply(source.colour);
		}
	}
	double Parameter(VectorPoint point) const {
		const auto delta = inverse.Apply(point)-from;
		if (source.type == PaintType::Radial) return std::sqrt(delta.x*delta.x+delta.y*delta.y)*invLength;
		if (source.type == PaintType::Diamond) return (std::abs(delta.x)+std::abs(delta.y))*invLength;
		if (source.type == PaintType::Conic) {
			const double turn = (std::atan2(delta.y,delta.x)-conicBaseAngle)*(1.0/(2*Pi));
			return turn-std::floor(turn);
		}
		return Dot(delta,direction)*invLength2;
	}
	bool CurvedGradient() const { return source.type == PaintType::Radial || source.type == PaintType::Conic; }
	bool IsSolid() const { return source.type == PaintType::None || source.type == PaintType::Solid; }
	VectorColour SolidPremul() const { return solidPremul; }
	int InteriorTileSize() const {
		if (source.type == PaintType::Conic) return 32;
		if (source.type == PaintType::Radial || source.type == PaintType::Diamond || source.type == PaintType::Linear) return 128;
		return 0;
	}
	VectorColour ColourForParam(double rawT) const {
		if (source.type == PaintType::None || source.type == PaintType::Solid) return solidPremul;
		const double t = std::clamp(rawT,0.0,1.0);
		for (size_t i = 1; i < stops.size(); ++i) if (t <= stops[i].at) {
			const auto& a = stops[i-1]; const auto& b = stops[i];
			return Blend(a.premul,b.premul,(t-a.at)*b.invSpan);
		}
		return stops.back().premul;
	}
	VectorColour Colour(VectorPoint point) const {
		if (source.type == PaintType::None || source.type == PaintType::Solid) return solidPremul;
		return ColourForParam(Parameter(point));
	}
	void Shape(const std::vector<VectorPoint>& shape, VectorMesh& output, const VectorOptions& options, double coverage = 1) const {
		if (CurvedGradient()) {
			// Coverage rectangles can span the entire aperture. Subdivide in
			// output pixels where needed so colours interpolate smoothly at any DPI,
			// without concentric alpha seams or a bitmap mask.
			if (shape.size() == 4 && shape[0].y == shape[1].y && shape[1].x == shape[2].x && shape[2].y == shape[3].y && shape[3].x == shape[0].x) {
				const PaintedPoint tl = Eval(shape[0]), tr = Eval(shape[1]), br = Eval(shape[2]), bl = Eval(shape[3]);
				if (source.type == PaintType::Radial) {
					double tMin = 0.0, tMax = 0.0;
					RadialRectParamRange(shape[0].x,shape[0].y,shape[2].x,shape[2].y,tl.t,tr.t,br.t,bl.t,tMin,tMax);
					if (tMax <= lowConstStop || tMin >= highConstStop) {
						EmitQuad(tl,tr,br,bl,output,options,coverage);
						return;
					}
					const double width = shape[2].x - shape[0].x, height = shape[2].y - shape[0].y;
					if (usePolarRadial && width >= 16.0 && height >= 16.0) {
						EmitRadialRect(shape[0].x,shape[0].y,shape[2].x,shape[2].y,tMin,tMax,output,options,coverage);
						return;
					}
				}
				CurvedRectangle(tl,tr,br,bl,output,options,coverage);
			} else {
				const PaintedPoint p0 = Eval(shape[0]);
				PaintedPoint prev = Eval(shape[1]);
				for (size_t i = 2; i < shape.size(); ++i) {
					const PaintedPoint curr = Eval(shape[i]);
					CurvedTriangle(p0,prev,curr,output,options,coverage);
					prev = curr;
				}
			}
			return;
		}
		if (source.type == PaintType::Diamond) {
			// |dx| + |dy| is exact affine on each quadrant (dx >= 0/<= 0, dy >= 0/<= 0).
			// Skip quadrants the shape does not enter and skip axis clipping when
			// all corners already lie on the kept side.
			double dxMin = std::numeric_limits<double>::infinity(), dxMax = -std::numeric_limits<double>::infinity();
			double dyMin = std::numeric_limits<double>::infinity(), dyMax = -std::numeric_limits<double>::infinity();
			for (const auto& p : shape) {
				const auto d = inverse.Apply(p)-from;
				dxMin = std::min(dxMin,d.x); dxMax = std::max(dxMax,d.x);
				dyMin = std::min(dyMin,d.y); dyMax = std::max(dyMax,d.y);
			}
			for (int sx : {-1, 1}) {
				if ((sx > 0 && dxMax <= 0.0) || (sx < 0 && dxMin >= 0.0)) continue;
				const bool needsClipX = (sx > 0 && dxMin < 0.0) || (sx < 0 && dxMax > 0.0);
				const std::vector<VectorPoint>* pieceX = &shape;
				if (needsClipX) {
					quadX.assign(shape.begin(),shape.end());
					ClipAxis(quadX,0,sx);
					if (quadX.size() < 3) continue;
					pieceX = &quadX;
				}
				for (int sy : {-1, 1}) {
					if ((sy > 0 && dyMax <= 0.0) || (sy < 0 && dyMin >= 0.0)) continue;
					const bool needsClipY = (sy > 0 && dyMin < 0.0) || (sy < 0 && dyMax > 0.0);
					const std::vector<VectorPoint>* pieceXY = pieceX;
					if (needsClipY) {
						quadXY.assign(pieceX->begin(),pieceX->end());
						ClipAxis(quadXY,1,sy);
						if (quadXY.size() < 3) continue;
						pieceXY = &quadXY;
					}
					EmitLinearPiece(*pieceXY,output,options,coverage,[&](VectorPoint p) {
						const auto d = inverse.Apply(p)-from;
						return (sx*d.x + sy*d.y)*invLength;
					});
				}
			}
			return;
		}
		if (source.type != PaintType::Linear) { Polygon(shape,output,options,coverage); return; }
		// Split at every stop plane. A triangle spanning several stops cannot
		// reproduce them by interpolating only the triangle's corner colours.
		// Clip keeps a shape wholly on the kept side of a plane unchanged and
		// empties one wholly on the other, so only crossing planes clip.
		EmitLinearPiece(shape,output,options,coverage,[&](VectorPoint p) { return Parameter(p); });
	}
private:
	struct StopEntry { double at, invSpan; VectorColour premul; };
	struct PaintedPoint { VectorPoint p; double t; VectorColour c; };
	struct ColouredVertex { double x, y, r, g, b, a; };
	struct RadialRing {
		double t = 0.0;
		VectorColour colour{};
		std::vector<VectorPoint> points;
		double minX = 0.0, minY = 0.0, maxX = 0.0, maxY = 0.0;
	};
	PaintedPoint Eval(VectorPoint p) const {
		const double t = Parameter(p);
		return {p, t, ColourForParam(t)};
	}
	void RadialRectParamRange(double x0, double y0, double x1, double y1,
		double tlT, double trT, double brT, double blT, double& tMin, double& tMax) const {
		tMax = std::max({tlT,trT,brT,blT});
		const auto d0 = inverse.Apply({x0,y0})-from;
		const auto d2 = inverse.Apply({x1,y1})-from;
		double gxMin, gxMax, gyMin, gyMax;
		if (isAxisAligned) {
			gxMin = std::min(d0.x,d2.x); gxMax = std::max(d0.x,d2.x);
			gyMin = std::min(d0.y,d2.y); gyMax = std::max(d0.y,d2.y);
		} else {
			const auto d1 = inverse.Apply({x1,y0})-from;
			const auto d3 = inverse.Apply({x0,y1})-from;
			gxMin = std::min({d0.x,d1.x,d2.x,d3.x}); gxMax = std::max({d0.x,d1.x,d2.x,d3.x});
			gyMin = std::min({d0.y,d1.y,d2.y,d3.y}); gyMax = std::max({d0.y,d1.y,d2.y,d3.y});
		}
		const double dx = gxMin > 0.0 ? gxMin : (gxMax < 0.0 ? -gxMax : 0.0);
		const double dy = gyMin > 0.0 ? gyMin : (gyMax < 0.0 ? -gyMax : 0.0);
		tMin = std::sqrt(dx*dx + dy*dy) * invLength;
	}
	void EnsureRadialRings() const {
		if (radialRingsBuilt) return;
		radialRingsBuilt = true;
		const unsigned n = radialSectors;
		radialCos.resize(n); radialSin.resize(n);
		const double step = (2.0 * Pi) / n;
		radialCosHalfStep = std::cos(0.5 * step);
		for (unsigned k = 0; k < n; ++k) {
			const double angle = k * step;
			radialCos[k] = std::cos(angle);
			radialSin[k] = std::sin(angle);
		}
		radialCenter = forward.Apply(from);
		auto addRing = [&](double t, const VectorColour& c) {
			RadialRing ring;
			ring.t = t;
			ring.colour = c;
			ring.points.resize(n);
			ring.minX = ring.minY = std::numeric_limits<double>::infinity();
			ring.maxX = ring.maxY = -std::numeric_limits<double>::infinity();
			const double r = t * radiusLength;
			for (unsigned k = 0; k < n; ++k) {
				const auto p = forward.Apply({from.x + r*radialCos[k], from.y + r*radialSin[k]});
				ring.points[k] = p;
				ring.minX = std::min(ring.minX,p.x); ring.minY = std::min(ring.minY,p.y);
				ring.maxX = std::max(ring.maxX,p.x); ring.maxY = std::max(ring.maxY,p.y);
			}
			radialRings.push_back(std::move(ring));
		};
		if (lowConstStop > 0.0) addRing(lowConstStop,stops.front().premul);
		for (const auto& stop : stops) {
			if (stop.at > lowConstStop && stop.at <= highConstStop) addRing(stop.at,stop.premul);
		}
	}
	static void ClipColouredRectEdge(std::vector<ColouredVertex>& poly, std::vector<ColouredVertex>& out,
		int axis, double edge, bool keepGreater) {
		if (poly.empty()) return;
		out.clear();
		auto dist = [&](const ColouredVertex& v) {
			return ((axis == 0 ? v.x : v.y) - edge) * (keepGreater ? 1.0 : -1.0);
		};
		ColouredVertex prev = poly.back();
		double prevD = dist(prev);
		for (const auto& cur : poly) {
			const double d = dist(cur);
			if ((d >= 0.0) != (prevD >= 0.0)) {
				const double f = prevD / (prevD - d);
				out.push_back({
					prev.x + (cur.x - prev.x) * f,
					prev.y + (cur.y - prev.y) * f,
					prev.r + (cur.r - prev.r) * f,
					prev.g + (cur.g - prev.g) * f,
					prev.b + (cur.b - prev.b) * f,
					prev.a + (cur.a - prev.a) * f
				});
			}
			if (d >= 0.0) out.push_back(cur);
			prev = cur; prevD = d;
		}
		poly.swap(out);
	}
	void EmitClippedColouredPoly(double x0, double y0, double x1, double y1,
		VectorMesh& output, const VectorOptions& options, double coverage) const {
		double minX = radialPoly[0].x, maxX = minX, minY = radialPoly[0].y, maxY = minY;
		for (size_t i = 1; i < radialPoly.size(); ++i) {
			minX = std::min(minX,radialPoly[i].x); maxX = std::max(maxX,radialPoly[i].x);
			minY = std::min(minY,radialPoly[i].y); maxY = std::max(maxY,radialPoly[i].y);
		}
		if (maxX <= x0 || minX >= x1 || maxY <= y0 || minY >= y1) return;
		if (minX < x0) ClipColouredRectEdge(radialPoly,radialClipScratch,0,x0,true);
		if (maxX > x1 && radialPoly.size() >= 3) ClipColouredRectEdge(radialPoly,radialClipScratch,0,x1,false);
		if (minY < y0 && radialPoly.size() >= 3) ClipColouredRectEdge(radialPoly,radialClipScratch,1,y0,true);
		if (maxY > y1 && radialPoly.size() >= 3) ClipColouredRectEdge(radialPoly,radialClipScratch,1,y1,false);
		if (radialPoly.size() < 3) return;
		double area = 0.0;
		for (size_t i = 0; i < radialPoly.size(); ++i) {
			const auto& a = radialPoly[i]; const auto& b = radialPoly[(i+1)%radialPoly.size()];
			area += a.x*b.y - a.y*b.x;
		}
		if (std::abs(area) < 2e-12) return;
		Require(output.vertices.size() + radialPoly.size() <= options.maximumVertices,"paint subdivision exceeds output vertex budget");
		const int base = static_cast<int>(output.vertices.size());
		for (const auto& v : radialPoly) {
			output.vertices.push_back({v.x,v.y,v.r*coverage,v.g*coverage,v.b*coverage,v.a*coverage});
		}
		for (int i = 2; i < static_cast<int>(radialPoly.size()); ++i) {
			output.indices.insert(output.indices.end(),{base,base+i-1,base+i});
		}
	}
	void EmitRadialRect(double x0, double y0, double x1, double y1, double tMin, double tMax,
		VectorMesh& output, const VectorOptions& options, double coverage) const {
		EnsureRadialRings();
		const unsigned n = radialSectors;
		if (radialRings.empty()) return;
		// Narrow the sector loop to the angular span of the rectangle when the
		// gradient origin lies outside it, avoiding O(N) work on small tiles.
		unsigned sectorStart = 0, sectorCount = n;
		if (tMin > 1e-6) {
			const VectorPoint g[4] = {
				inverse.Apply({x0,y0})-from, inverse.Apply({x1,y0})-from,
				inverse.Apply({x1,y1})-from, inverse.Apply({x0,y1})-from
			};
			double angles[4];
			for (int i = 0; i < 4; ++i) {
				double a = std::atan2(g[i].y,g[i].x);
				if (a < 0.0) a += 2.0 * Pi;
				angles[i] = a;
			}
			std::sort(angles,angles+4);
			// Find the largest angular gap between consecutive sorted angles.
			double maxGap = (angles[0] + 2.0 * Pi) - angles[3];
			int gapIdx = 3;
			for (int i = 0; i < 3; ++i) {
				const double gap = angles[i+1] - angles[i];
				if (gap > maxGap) { maxGap = gap; gapIdx = i; }
			}
			const double span = 2.0 * Pi - maxGap;
			if (span < Pi) {
				const double aStart = angles[(gapIdx + 1) & 3];
				const double invStep = static_cast<double>(n) / (2.0 * Pi);
				const int k0 = static_cast<int>(std::floor(aStart * invStep)) - 1;
				const int k1 = static_cast<int>(std::ceil((aStart + span) * invStep)) + 1;
				const unsigned count = static_cast<unsigned>(std::max(1, k1 - k0));
				if (count < n) {
					sectorStart = static_cast<unsigned>((k0 % static_cast<int>(n) + static_cast<int>(n)) % static_cast<int>(n));
					sectorCount = count;
				}
			}
		}
		// Innermost disk from center (t=0) to radialRings[0].
		const auto& firstRing = radialRings.front();
		const auto& c0 = stops.front().premul;
		const auto& c1 = firstRing.colour;
		const bool innerInvisible = c0.r == 0.0 && c0.g == 0.0 && c0.b == 0.0 && c0.a == 0.0 &&
			c1.r == 0.0 && c1.g == 0.0 && c1.b == 0.0 && c1.a == 0.0;
		if (!innerInvisible && tMin <= firstRing.t && !(firstRing.maxX <= x0 || firstRing.minX >= x1 || firstRing.maxY <= y0 || firstRing.minY >= y1)) {
			for (unsigned s = 0; s < sectorCount; ++s) {
				const unsigned k = (sectorStart + s) >= n ? (sectorStart + s - n) : (sectorStart + s);
				const unsigned kn = (k + 1) == n ? 0u : (k + 1);
				const auto& p1 = firstRing.points[k];
				const auto& p2 = firstRing.points[kn];
				radialPoly.clear();
				radialPoly.push_back({radialCenter.x,radialCenter.y,c0.r,c0.g,c0.b,c0.a});
				radialPoly.push_back({p1.x,p1.y,c1.r,c1.g,c1.b,c1.a});
				radialPoly.push_back({p2.x,p2.y,c1.r,c1.g,c1.b,c1.a});
				EmitClippedColouredPoly(x0,y0,x1,y1,output,options,coverage);
			}
		}
		// Concentric stop bands between successive rings.
		for (size_t i = 1; i < radialRings.size(); ++i) {
			const auto& inner = radialRings[i-1];
			const auto& outer = radialRings[i];
			if (tMax < inner.t * radialCosHalfStep || tMin > outer.t) continue;
			if (outer.maxX <= x0 || outer.minX >= x1 || outer.maxY <= y0 || outer.minY >= y1) continue;
			const auto& ci = inner.colour;
			const auto& co = outer.colour;
			for (unsigned s = 0; s < sectorCount; ++s) {
				const unsigned k = (sectorStart + s) >= n ? (sectorStart + s - n) : (sectorStart + s);
				const unsigned kn = (k + 1) == n ? 0u : (k + 1);
				const auto& i0 = inner.points[k]; const auto& i1 = inner.points[kn];
				const auto& o0 = outer.points[k]; const auto& o1 = outer.points[kn];
				radialPoly.clear();
				radialPoly.push_back({i0.x,i0.y,ci.r,ci.g,ci.b,ci.a});
				radialPoly.push_back({o0.x,o0.y,co.r,co.g,co.b,co.a});
				radialPoly.push_back({o1.x,o1.y,co.r,co.g,co.b,co.a});
				radialPoly.push_back({i1.x,i1.y,ci.r,ci.g,ci.b,ci.a});
				EmitClippedColouredPoly(x0,y0,x1,y1,output,options,coverage);
			}
		}
		// Outer constant region beyond highConstStop, expanded by 1/cos(Pi/n) so the
		// inscribed regular n-gon strictly covers all four corners of the rectangle.
		const auto& lastRing = radialRings.back();
		if (tMax > lastRing.t * radialCosHalfStep) {
			const double outerR = ((tMax / radialCosHalfStep) * 1.01 + 1e-4) * radiusLength;
			const auto& co = stops.back().premul;
			for (unsigned s = 0; s < sectorCount; ++s) {
				const unsigned k = (sectorStart + s) >= n ? (sectorStart + s - n) : (sectorStart + s);
				const unsigned kn = (k + 1) == n ? 0u : (k + 1);
				const auto& i0 = lastRing.points[k]; const auto& i1 = lastRing.points[kn];
				const auto o0 = forward.Apply({from.x + outerR*radialCos[k], from.y + outerR*radialSin[k]});
				const auto o1 = forward.Apply({from.x + outerR*radialCos[kn], from.y + outerR*radialSin[kn]});
				radialPoly.clear();
				radialPoly.push_back({i0.x,i0.y,co.r,co.g,co.b,co.a});
				radialPoly.push_back({o0.x,o0.y,co.r,co.g,co.b,co.a});
				radialPoly.push_back({o1.x,o1.y,co.r,co.g,co.b,co.a});
				radialPoly.push_back({i1.x,i1.y,co.r,co.g,co.b,co.a});
				EmitClippedColouredPoly(x0,y0,x1,y1,output,options,coverage);
			}
		}
	}
	template<typename ParamFn>
	void EmitLinearPiece(const std::vector<VectorPoint>& piece, VectorMesh& output, const VectorOptions& options, double coverage, ParamFn paramFn) const {
		corners.clear();
		double tMin = std::numeric_limits<double>::infinity(), tMax = -std::numeric_limits<double>::infinity();
		for (const auto& point : piece) {
			const double t = paramFn(point);
			corners.push_back(t);
			tMin = std::min(tMin,t); tMax = std::max(tMax,t);
		}
		if (tMax <= lowConstStop) {
			EmitConstantPoly(piece,stops.front().premul,output,options,coverage); return;
		}
		if (tMin >= highConstStop) {
			EmitConstantPoly(piece,stops.back().premul,output,options,coverage); return;
		}
		for (size_t i = 0; i <= stops.size(); ++i) {
			const bool low = i > 0, high = i < stops.size();
			if (low && tMax <= stops[i-1].at) continue;
			if (high && tMin >= stops[i].at) continue;
			const int below = low ? Side(stops[i-1].at,true) : 1, above = high ? Side(stops[i].at,false) : 1;
			if (below < 0 || above < 0) continue;
			if (below > 0 && above > 0) { PolygonWithParam(piece,output,options,coverage,paramFn); continue; }
			polygon.assign(piece.begin(),piece.end());
			if (low) ClipWithParam(polygon,stops[i-1].at,true,paramFn);
			if (high) ClipWithParam(polygon,stops[i].at,false,paramFn);
			PolygonWithParam(polygon,output,options,coverage,paramFn);
		}
	}
	void EmitConstantPoly(const std::vector<VectorPoint>& poly, const VectorColour& c,
		VectorMesh& output, const VectorOptions& options, double coverage) const {
		if (poly.size() < 3 || std::abs(SignedArea(poly)) < 1e-12) return;
		Require(output.vertices.size()+poly.size() <= options.maximumVertices,"paint subdivision exceeds output vertex budget");
		const int base = static_cast<int>(output.vertices.size());
		const double r = c.r*coverage, g = c.g*coverage, b = c.b*coverage, a = c.a*coverage;
		for (auto p : poly) output.vertices.push_back({p.x,p.y,r,g,b,a});
		for (int i = 2; i < static_cast<int>(poly.size()); ++i) output.indices.insert(output.indices.end(),{base,base+i-1,base+i});
	}
	void ClipAxis(std::vector<VectorPoint>& poly, int axis, int sign) const {
		if (poly.empty()) return;
		auto& clipped = clipScratch;
		clipped.clear();
		auto evalAxis = [&](VectorPoint p) {
			const auto d = inverse.Apply(p)-from;
			return (axis == 0 ? d.x : d.y) * sign;
		};
		auto previous = poly.back();
		double before = evalAxis(previous);
		for (auto point : poly) {
			const double distance = evalAxis(point);
			if ((distance >= 0) != (before >= 0)) clipped.push_back(previous+(point-previous)*(before/(before-distance)));
			if (distance >= 0) clipped.push_back(point);
			previous = point; before = distance;
		}
		poly.swap(clipped);
	}
	void EmitQuad(const PaintedPoint& tl, const PaintedPoint& tr, const PaintedPoint& br, const PaintedPoint& bl,
		VectorMesh& output, const VectorOptions& options, double coverage) const {
		if ((br.p.x - tl.p.x) * (br.p.y - tl.p.y) < 1e-12) return;
		Require(output.vertices.size()+4 <= options.maximumVertices,"paint subdivision exceeds output vertex budget");
		const int base = static_cast<int>(output.vertices.size());
		output.vertices.push_back({tl.p.x,tl.p.y,tl.c.r*coverage,tl.c.g*coverage,tl.c.b*coverage,tl.c.a*coverage});
		output.vertices.push_back({tr.p.x,tr.p.y,tr.c.r*coverage,tr.c.g*coverage,tr.c.b*coverage,tr.c.a*coverage});
		output.vertices.push_back({br.p.x,br.p.y,br.c.r*coverage,br.c.g*coverage,br.c.b*coverage,br.c.a*coverage});
		output.vertices.push_back({bl.p.x,bl.p.y,bl.c.r*coverage,bl.c.g*coverage,bl.c.b*coverage,bl.c.a*coverage});
		output.indices.insert(output.indices.end(),{base,base+1,base+2,base,base+2,base+3});
	}
	void EmitTriangle(const PaintedPoint& a, const PaintedPoint& b, const PaintedPoint& c,
		VectorMesh& output, const VectorOptions& options, double coverage) const {
		if (std::abs(Cross(b.p-a.p,c.p-a.p))*0.5 < 1e-12) return;
		Require(output.vertices.size()+3 <= options.maximumVertices,"paint subdivision exceeds output vertex budget");
		const int base = static_cast<int>(output.vertices.size());
		output.vertices.push_back({a.p.x,a.p.y,a.c.r*coverage,a.c.g*coverage,a.c.b*coverage,a.c.a*coverage});
		output.vertices.push_back({b.p.x,b.p.y,b.c.r*coverage,b.c.g*coverage,b.c.b*coverage,b.c.a*coverage});
		output.vertices.push_back({c.p.x,c.p.y,c.c.r*coverage,c.c.g*coverage,c.c.b*coverage,c.c.a*coverage});
		output.indices.insert(output.indices.end(),{base,base+1,base+2});
	}
	bool CurvedTriangleIsAccurate(const PaintedPoint& a, const PaintedPoint& b, const PaintedPoint& c,
		const PaintedPoint& ab, const PaintedPoint& bc, const PaintedPoint& ac) const {
		const auto near = [](const VectorColour& x, const VectorColour& y) {
			return std::max({std::abs(x.r-y.r),std::abs(x.g-y.g),std::abs(x.b-y.b),std::abs(x.a-y.a)}) <= 1.0/255;
		};
		if (!near(ab.c,Blend(a.c,b.c,.5)) || !near(bc.c,Blend(b.c,c.c,.5)) || !near(ac.c,Blend(a.c,c.c,.5))) return false;
		const PaintedPoint center = Eval((a.p+b.p+c.p)*(1.0/3));
		if (!near(center.c,Blend(Blend(a.c,b.c,.5),c.c,1.0/3))) return false;
		// Keep narrow stops from disappearing between equal endpoint colours.
		const double low = std::min({a.t,b.t,c.t,ab.t,bc.t,ac.t,center.t});
		const double high = std::max({a.t,b.t,c.t,ab.t,bc.t,ac.t,center.t});
		const double minR = std::min({a.c.r,b.c.r,c.c.r})-1.0/255, maxR = std::max({a.c.r,b.c.r,c.c.r})+1.0/255;
		const double minG = std::min({a.c.g,b.c.g,c.c.g})-1.0/255, maxG = std::max({a.c.g,b.c.g,c.c.g})+1.0/255;
		const double minB = std::min({a.c.b,b.c.b,c.c.b})-1.0/255, maxB = std::max({a.c.b,b.c.b,c.c.b})+1.0/255;
		const double minA = std::min({a.c.a,b.c.a,c.c.a})-1.0/255, maxA = std::max({a.c.a,b.c.a,c.c.a})+1.0/255;
		for (const auto& stop : stops) if (stop.at > low+1e-9 && stop.at < high-1e-9) {
			const auto& color = stop.premul;
			if (color.r < minR || color.r > maxR || color.g < minG || color.g > maxG ||
				color.b < minB || color.b > maxB || color.a < minA || color.a > maxA) return false;
		}
		return true;
	}
	void CurvedRectangle(const PaintedPoint& tl, const PaintedPoint& tr, const PaintedPoint& br, const PaintedPoint& bl,
		VectorMesh& output, const VectorOptions& options, double coverage) const {
		const double width = br.p.x-tl.p.x, height = br.p.y-tl.p.y;
		if (std::max(width,height) <= 5.5) {
			EmitQuad(tl,tr,br,bl,output,options,coverage); return;
		}
		const PaintedPoint topMid = Eval({(tl.p.x+tr.p.x)*.5, tl.p.y});
		const PaintedPoint rightMid = Eval({br.p.x, (tr.p.y+br.p.y)*.5});
		const PaintedPoint diagMid = Eval({(tl.p.x+br.p.x)*.5, (tl.p.y+br.p.y)*.5});
		const bool splitX = width >= height;
		if (CurvedTriangleIsAccurate(tl,tr,br,topMid,rightMid,diagMid)) {
			const PaintedPoint bottomMid = Eval({(bl.p.x+br.p.x)*.5, bl.p.y});
			const PaintedPoint leftMid = Eval({tl.p.x, (tl.p.y+bl.p.y)*.5});
			if (CurvedTriangleIsAccurate(tl,br,bl,diagMid,bottomMid,leftMid)) {
				EmitQuad(tl,tr,br,bl,output,options,coverage); return;
			}
			// Reuse already evaluated edge midpoints when recursing.
			if (splitX) {
				CurvedRectangle(tl,topMid,bottomMid,bl,output,options,coverage);
				CurvedRectangle(topMid,tr,br,bottomMid,output,options,coverage);
			} else {
				CurvedRectangle(tl,tr,rightMid,leftMid,output,options,coverage);
				CurvedRectangle(leftMid,rightMid,br,bl,output,options,coverage);
			}
			return;
		}
		// Coverage commonly emits wide one-pixel rows. Split rectangles before
		// triangulating, avoiding a tree of almost-flat sliver triangles.
		if (splitX) {
			const PaintedPoint bottomMid = Eval({(bl.p.x+br.p.x)*.5, bl.p.y});
			CurvedRectangle(tl,topMid,bottomMid,bl,output,options,coverage);
			CurvedRectangle(topMid,tr,br,bottomMid,output,options,coverage);
		} else {
			const PaintedPoint leftMid = Eval({tl.p.x, (tl.p.y+bl.p.y)*.5});
			CurvedRectangle(tl,tr,rightMid,leftMid,output,options,coverage);
			CurvedRectangle(leftMid,rightMid,br,bl,output,options,coverage);
		}
	}
	void CurvedTriangle(const PaintedPoint& a, const PaintedPoint& b, const PaintedPoint& c,
		VectorMesh& output, const VectorOptions& options, double coverage, unsigned depth = 0) const {
		const double ab2 = Dot(b.p-a.p,b.p-a.p), bc2 = Dot(c.p-b.p,c.p-b.p), ca2 = Dot(a.p-c.p,a.p-c.p);
		if (std::max({ab2,bc2,ca2}) <= 64 || depth == 32) { EmitTriangle(a,b,c,output,options,coverage); return; }
		const PaintedPoint ab = Eval((a.p+b.p)*.5), bc = Eval((b.p+c.p)*.5), ac = Eval((a.p+c.p)*.5);
		if (CurvedTriangleIsAccurate(a,b,c,ab,bc,ac)) { EmitTriangle(a,b,c,output,options,coverage); return; }
		if (ab2 >= bc2 && ab2 >= ca2) {
			CurvedTriangle(a,ab,c,output,options,coverage,depth+1); CurvedTriangle(ab,b,c,output,options,coverage,depth+1);
		} else if (bc2 >= ca2) {
			CurvedTriangle(a,b,bc,output,options,coverage,depth+1); CurvedTriangle(a,bc,c,output,options,coverage,depth+1);
		} else {
			CurvedTriangle(a,b,ac,output,options,coverage,depth+1); CurvedTriangle(ac,b,c,output,options,coverage,depth+1);
		}
	}
	static void Validate(VectorColour c) {
		for (double value : {c.r,c.g,c.b,c.a}) Require(std::isfinite(value) && value >= 0 && value <= 1,"paint colour must be finite normalized RGBA");
	}
	// Clip's own keep test for every corner of the shape: 1 when all keep
	// their place, -1 when none does, 0 when the plane crosses the shape.
	int Side(double edge, bool greater) const {
		bool all = true, none = true;
		for (const double parameter : corners) ((parameter-edge)*(greater ? 1 : -1) >= 0 ? none : all) = false;
		return all ? 1 : none ? -1 : 0;
	}
	template<typename ParamFn>
	void ClipWithParam(std::vector<VectorPoint>& poly, double edge, bool greater, ParamFn paramFn) const {
		if (poly.empty()) return;
		auto& clipped = clipScratch;
		clipped.clear();
		auto previous = poly.back();
		double before = (paramFn(previous)-edge)*(greater ? 1 : -1);
		for (auto point : poly) {
			const double distance = (paramFn(point)-edge)*(greater ? 1 : -1);
			if ((distance >= 0) != (before >= 0)) clipped.push_back(previous+(point-previous)*(before/(before-distance)));
			if (distance >= 0) clipped.push_back(point);
			previous = point; before = distance;
		}
		poly.swap(clipped);
	}
	template<typename ParamFn>
	void PolygonWithParam(const std::vector<VectorPoint>& poly, VectorMesh& output, const VectorOptions& options, double coverage, ParamFn paramFn) const {
		if (poly.size() < 3 || std::abs(SignedArea(poly)) < 1e-12) return;
		Require(output.vertices.size()+poly.size() <= options.maximumVertices,"paint subdivision exceeds output vertex budget");
		const int base = static_cast<int>(output.vertices.size());
		for (auto p : poly) { const auto c = ColourForParam(paramFn(p)); output.vertices.push_back({p.x,p.y,c.r*coverage,c.g*coverage,c.b*coverage,c.a*coverage}); }
		for (int i = 2; i < static_cast<int>(poly.size()); ++i) output.indices.insert(output.indices.end(),{base,base+i-1,base+i});
	}
	void Polygon(const std::vector<VectorPoint>& poly, VectorMesh& output, const VectorOptions& options, double coverage) const {
		if (poly.size() < 3 || std::abs(SignedArea(poly)) < 1e-12) return;
		Require(output.vertices.size()+poly.size() <= options.maximumVertices,"paint subdivision exceeds output vertex budget");
		const int base = static_cast<int>(output.vertices.size());
		if (source.type == PaintType::None || source.type == PaintType::Solid) {
			const double r = solidPremul.r*coverage, g = solidPremul.g*coverage, b = solidPremul.b*coverage, a = solidPremul.a*coverage;
			for (auto p : poly) output.vertices.push_back({p.x,p.y,r,g,b,a});
		} else {
			for (auto p : poly) { const auto c = Colour(p); output.vertices.push_back({p.x,p.y,c.r*coverage,c.g*coverage,c.b*coverage,c.a*coverage}); }
		}
		for (int i = 2; i < static_cast<int>(poly.size()); ++i) output.indices.insert(output.indices.end(),{base,base+i-1,base+i});
	}
	const VectorPaint& source;
	VectorTransform forward, inverse;
	VectorPoint from, direction;
	double length2 = 1, radiusLength = 1, invLength = 1, invLength2 = 1, conicBaseAngle = 0;
	double lowConstStop = 0, highConstStop = 1;
	bool isAxisAligned = false, usePolarRadial = false;
	unsigned radialSectors = 0;
	VectorColour solidPremul{};
	std::vector<StopEntry> stops;
	// Cached concentric stop-ring geometry, built lazily once per path fill.
	mutable bool radialRingsBuilt = false;
	mutable double radialCosHalfStep = 1.0;
	mutable VectorPoint radialCenter{};
	mutable std::vector<double> radialCos, radialSin;
	mutable std::vector<RadialRing> radialRings;
	// Per-shape scratch, reused across the many cells of one path.
	mutable std::vector<double> corners;
	mutable std::vector<VectorPoint> polygon, clipScratch, quadX, quadXY;
	mutable std::vector<ColouredVertex> radialPoly, radialClipScratch;
};

// Integrate normalized region boundaries over output pixel cells. For each
// oriented edge, Green's theorem gives coverage as integral(clamp(x-X,0,1) dy).
// Resolve all edges before painting, so holes and overlapping stroke segments
// cannot darken themselves and there are no internal triangulation seams.
class Coverage {
public:
	explicit Coverage(const VectorOptions& options) : options(options) {
		bounds = options.pixelBounds.value_or(VectorPixelBounds{-1000000,-1000000,1000000,1000000});
		events.reserve(4096);
	}
	void Edge(VectorPoint a, VectorPoint b) {
		if (a.y == b.y || bounds.left == bounds.right || bounds.top == bounds.bottom) return;
		const double sign = a.y < b.y ? 1 : -1;
		if (a.y > b.y) std::swap(a,b);
		const int top = std::max(bounds.top,static_cast<int>(std::floor(a.y)));
		const int bottom = std::min(bounds.bottom,static_cast<int>(std::ceil(b.y)));
		Require(bottom-top <= 65536,"coverage edge exceeds row budget; provide viewport bounds");
		const double slope = (b.x-a.x)/(b.y-a.y);
		for (int row = top; row < bottom; ++row) {
			Charge();
			const double y0 = std::max(a.y,static_cast<double>(row));
			const double y1 = std::min(b.y,static_cast<double>(row+1));
			const double dy = sign*(y1-y0);
			const double x0 = a.x+(y0-a.y)*slope;
			const double x1 = a.x+(y1-a.y)*slope;
			const double low = std::min(x0,x1), high = std::max(x0,x1);
			const int first = static_cast<int>(std::floor(low));
			Range(row,bounds.left,first,dy);
			// Only columns crossed by this edge need a partial-cell integral.
			// A vertical edge has one such column, including integer-aligned edges.
			const int last = high == low ? first+1 : static_cast<int>(std::ceil(high));
			for (int column = std::max(first,bounds.left); column < std::min(last,bounds.right); ++column) {
				Charge();
				const double average = MeanCoverage(low-column,high-column);
				Range(row,column,column+1,dy*average);
			}
		}
	}
	void Emit(const Paint& paint, VectorMesh& output) {
		// Edges arrive in contour order, but coverage resolves one pixel row at
		// a time. Bin dense rows first so their handful of x events need only
		// tiny local sorts, rather than sorting the whole rotated path by y/x.
		// Sparse far-apart contours retain the bounded comparison-sort path.
		int firstRow=0,lastRow=-1;
		if (!events.empty()) {
			firstRow=lastRow=events.front().y;
			for (const auto& event:events) { firstRow=std::min(firstRow,event.y); lastRow=std::max(lastRow,event.y); }
		}
		const size_t rows=size_t(lastRow-firstRow+1);
		if (rows && rows<=events.size()) {
			std::vector<size_t> offsets(rows+1);
			for (const auto& event:events) ++offsets[size_t(event.y-firstRow)+1];
			for (size_t row=1;row<offsets.size();++row) offsets[row]+=offsets[row-1];
			auto next=offsets;
			std::vector<Event> sorted(events.size());
			for (const auto& event:events) sorted[next[size_t(event.y-firstRow)]++]=event;
			for (size_t row=0;row<rows;++row)
				std::sort(sorted.begin()+offsets[row],sorted.begin()+offsets[row+1],[](const Event& a,const Event& b){return a.x<b.x;});
			events.swap(sorted);
		} else std::sort(events.begin(),events.end(),[](const Event& a,const Event& b){return a.y!=b.y ? a.y<b.y : a.x<b.x;});
		struct Rectangle { int left, top, right, bottom; double coverage; };
		std::vector<Rectangle> rectangles;
		rectangles.reserve(std::min<size_t>(events.size() / 2 + 16, 16384));
		// A row's runs reach emit left to right and never overlap, so they are
		// already in key order: a binary search of the previous row's runs
		// finds a rectangle to extend.
		struct Run { int left, right; size_t rectangle; };
		std::vector<Run> previous, current;
		size_t index = 0;
		while (index < events.size()) {
			const int row = events[index].y;
			current.clear();
			size_t prevIdx = 0;
			auto emitRectangle = [&](int left, int right, double coverage) {
				if (left >= right || coverage == 0) return;
				while (prevIdx < previous.size() && (previous[prevIdx].left < left ||
					(previous[prevIdx].left == left && previous[prevIdx].right < right))) {
					++prevIdx;
				}
				if (prevIdx < previous.size() && previous[prevIdx].left == left && previous[prevIdx].right == right &&
					rectangles[previous[prevIdx].rectangle].bottom == row &&
					std::abs(rectangles[previous[prevIdx].rectangle].coverage-coverage) < 1e-12) {
					rectangles[previous[prevIdx].rectangle].bottom = row+1;
					current.push_back({left,right,previous[prevIdx].rectangle});
					++prevIdx;
				} else {
					Require(rectangles.size() < options.maximumVertices/4,"coverage exceeds output rectangle budget");
					current.push_back({left,right,rectangles.size()}); rectangles.push_back({left,row,right,row+1,coverage});
				}
			};
			const bool tileGradient = paint.InteriorTileSize() > 0;
			auto emit = [&](int left, int right, double coverage) {
				if (coverage != 1 || !tileGradient) { emitRectangle(left,right,coverage); return; }
				// Decompose full-coverage gradient runs into aligned power-of-2
				// interior columns (>= 8 px) with single narrow edge stubs so
				// curved/diagonal boundaries merge cleanly without 1/2/4-px churn.
				while (left < right) {
					const unsigned int rem = static_cast<unsigned int>(right - left);
					if (rem <= 8u) { emitRectangle(left,right,coverage); break; }
					const int mod8 = left & 7;
					if (mod8 != 0) {
						const int next = std::min(right, left + (8 - mod8));
						emitRectangle(left,next,coverage); left = next; continue;
					}
					unsigned int step = 4096u;
					while (step > rem) step >>= 1;
					const unsigned int uleft = static_cast<unsigned int>(left);
					if (uleft != 0u) {
						const unsigned int lowbit = uleft & (~uleft + 1u);
						if (lowbit < step) step = lowbit;
					}
					emitRectangle(left, left + static_cast<int>(step), coverage);
					left += static_cast<int>(step);
				}
			};
			double sum = 0, pendingCoverage = 0;
			int pendingLeft = events[index].x, pendingRight = pendingLeft;
			while (index < events.size() && events[index].y == row) {
				const int x = events[index].x;
				do { sum += events[index++].delta; } while (index < events.size() && events[index].y == row && events[index].x == x);
				// Intersections of tightly joined round strokes can accumulate a
				// few ten-thousandths of pixel area (the initialization wordmark's
				// Q is one case; the title wordmark's K halo and wide nested rim
				// strokes reach 3.5e-4 at some sizes, e.g. 2560x1440). A failure
				// drops the whole path, so clamp anything under half an 8-bit
				// alpha step (1/512) and keep rejecting genuine overlapping
				// coverage, which sums to whole pixels.
				constexpr double residue = 1.0/512;
				if (sum < -residue || sum > 1+residue) {
					std::ostringstream message;
					message.precision(17);
					message << "normalized coverage escaped zero-to-one range at " << x << "," << row << ": " << sum;
					throw Failure{message.str()};
				}
				const double coverage = std::abs(sum) < 1e-10 ? 0 : std::abs(sum-1) < 1e-10 ? 1 : std::clamp(sum,0.0,1.0);
				const int right = index < events.size() && events[index].y == row ? events[index].x : x;
				if (x == pendingRight && std::abs(coverage-pendingCoverage) < 1e-12) pendingRight = right;
				else { emit(pendingLeft,pendingRight,pendingCoverage); pendingLeft = x; pendingRight = right; pendingCoverage = coverage; }
			}
			emit(pendingLeft,pendingRight,pendingCoverage);
			Require(std::abs(sum) < 1e-7,"coverage row has an unclosed boundary");
			previous.swap(current);
		}
		if (paint.IsSolid()) {
			const size_t n = rectangles.size();
			Require(output.vertices.size() + n * 4 <= options.maximumVertices,"paint subdivision exceeds output vertex budget");
			output.vertices.reserve(output.vertices.size() + n * 4);
			output.indices.reserve(output.indices.size() + n * 6);
			const auto c = paint.SolidPremul();
			for (const auto& r : rectangles) {
				const int base = static_cast<int>(output.vertices.size());
				const double cr = c.r * r.coverage, cg = c.g * r.coverage, cb = c.b * r.coverage, ca = c.a * r.coverage;
				const double x0 = static_cast<double>(r.left), y0 = static_cast<double>(r.top);
				const double x1 = static_cast<double>(r.right), y1 = static_cast<double>(r.bottom);
				output.vertices.push_back({x0,y0,cr,cg,cb,ca});
				output.vertices.push_back({x1,y0,cr,cg,cb,ca});
				output.vertices.push_back({x1,y1,cr,cg,cb,ca});
				output.vertices.push_back({x0,y1,cr,cg,cb,ca});
				output.indices.push_back(base);   output.indices.push_back(base+1); output.indices.push_back(base+2);
				output.indices.push_back(base);   output.indices.push_back(base+2); output.indices.push_back(base+3);
			}
			return;
		}
		std::vector<VectorPoint> cell(4);
		for (const auto& r : rectangles) {
			cell[0] = {static_cast<double>(r.left),static_cast<double>(r.top)};
			cell[1] = {static_cast<double>(r.right),static_cast<double>(r.top)};
			cell[2] = {static_cast<double>(r.right),static_cast<double>(r.bottom)};
			cell[3] = {static_cast<double>(r.left),static_cast<double>(r.bottom)};
			paint.Shape(cell,output,options,r.coverage);
		}
	}
private:
	struct Event { int y, x; double delta; };
	static double MeanCoverage(double low, double high) {
		if (high <= 0) return 0;
		if (low >= 1) return 1;
		// Subtracting antiderivatives at almost-equal endpoints loses precision
		// on near-vertical tessellator edges. Integrate their trapezoid directly.
		if (low >= 0 && high <= 1) return .5*(low+high);
		const double a = std::clamp(low,0.0,1.0), b = std::clamp(high,0.0,1.0);
		return (.5*(a+b)*(b-a)+std::max(0.0,high-1))/(high-low);
	}
	void Charge() { Require(++work <= 2097152,"coverage exceeds edge-work budget"); }
	void Range(int y, int left, int right, double value) {
		left = std::max(left,bounds.left); right = std::min(right,bounds.right);
		if (left >= right || value == 0) return;
		Require(events.size()+2 <= 1048576,"coverage exceeds event-memory budget");
		events.push_back({y,left,value}); events.push_back({y,right,-value});
	}
	const VectorOptions& options;
	VectorPixelBounds bounds;
	std::vector<Event> events;
	size_t work = 0;
};

void Fill(const Contours& contours, FillRule rule, const VectorPaint& paint, const VectorOptions& options, VectorMesh& output) {
	// Fast path for a single strictly convex 3- or 4-vertex polygon (rectangles,
	// plates, scope ticks/bars, masks): bypass libtess2 arena allocation and
	// sweep completely while preserving identical coverage and paint semantics.
	const Contour* singleContour = nullptr;
	size_t validContours = 0;
	for (const auto& contour : contours) {
		if (contour.points.size() < 3) continue;
		singleContour = &contour;
		if (++validContours > 1) break;
	}
	if (validContours == 0) return;
	if (validContours == 1 && singleContour->points.size() <= 4) {
		const size_t n = singleContour->points.size();
		VectorPoint transformed[4];
		for (size_t i = 0; i < n; ++i) {
			transformed[i] = options.transform.Apply(singleContour->points[i]);
			Require(Finite(transformed[i]) && std::abs(transformed[i].x) <= 1000000 && std::abs(transformed[i].y) <= 1000000,
				"output path coordinate exceeds supported range");
		}
		double area = 0.0, turn = 0.0;
		bool convex = true;
		for (size_t i = 0; i < n; ++i) {
			const auto& a = transformed[i];
			const auto& b = transformed[(i + 1) % n];
			const auto& c = transformed[(i + 2) % n];
			area += Cross(a, b);
			const double bend = Cross(b - a, c - b);
			if (std::abs(bend) > 1e-12) {
				if (turn != 0.0 && (bend > 0.0) != (turn > 0.0)) { convex = false; break; }
				turn = bend;
			}
		}
		if (convex && turn != 0.0 && std::abs(area) > 1e-12) {
			Paint evaluator(paint, options);
			if (options.antialias) {
				Coverage coverage(options);
				for (size_t i = 0; i < n; ++i) {
					const auto& a = transformed[i];
					const auto& b = transformed[(i + 1) % n];
					if (area > 0.0) coverage.Edge(a, b); else coverage.Edge(b, a);
				}
				coverage.Emit(evaluator, output);
			} else {
				std::vector<VectorPoint> tri(3);
				for (size_t i = 2; i < n; ++i) {
					tri[0] = transformed[0]; tri[1] = transformed[i - 1]; tri[2] = transformed[i];
					evaluator.Shape(tri, output, options);
				}
			}
			return;
		}
	}
	AllocationBudget budget;
	TESSalloc allocator{};
	allocator.memalloc = Allocate; allocator.memrealloc = Reallocate; allocator.memfree = Deallocate; allocator.userData = &budget;
	std::unique_ptr<TESStesselator,decltype(&tessDeleteTess)> tess(tessNewTess(&allocator),tessDeleteTess);
	Require(tess != nullptr,"cannot allocate polygon tessellator");
	size_t vertices = 0;
	for (const auto& contour : contours) {
		if (contour.points.size() < 3) continue;
		std::vector<TESSreal> points;
		for (auto p : contour.points) {
			p = options.transform.Apply(p);
			Require(Finite(p) && std::abs(p.x) <= 1000000 && std::abs(p.y) <= 1000000,"output path coordinate exceeds supported range");
			points.push_back(static_cast<TESSreal>(p.x)); points.push_back(static_cast<TESSreal>(p.y));
		}
		tessAddContour(tess.get(),2,points.data(),2*sizeof(TESSreal),static_cast<int>(contour.points.size()));
		Require(tessGetStatus(tess.get()) == TESS_STATUS_OK,"polygon input rejected or exceeds memory budget");
		vertices += contour.points.size();
	}
	if (!vertices) return;
	const TESSreal normal[3] = {0,0,1};
	Require(tessTesselate(tess.get(),rule == FillRule::EvenOdd ? TESS_WINDING_ODD : TESS_WINDING_NONZERO,options.antialias ? TESS_BOUNDARY_CONTOURS : TESS_POLYGONS,3,2,normal) != 0,"polygon tessellation failed or exceeds memory budget");
	const int vertexCount = tessGetVertexCount(tess.get()), elementCount = tessGetElementCount(tess.get());
	Require(vertexCount >= 0 && static_cast<size_t>(vertexCount) <= options.maximumVertices,"polygon intersections exceed vertex budget");
	const TESSreal* points = tessGetVertices(tess.get());
	const TESSindex* indices = tessGetElements(tess.get());
	Paint evaluator(paint,options);
	if (options.antialias) {
		Coverage coverage(options);
		for (int i = 0; i < elementCount; ++i) {
			const int base = indices[i*2], count = indices[i*2+1];
			Require(base >= 0 && count >= 0 && base <= vertexCount && count <= vertexCount-base,"invalid boundary contour output");
			for (int j = 0; j < count; ++j) {
				const int a = base+j, b = base+(j+1)%count;
				coverage.Edge({points[a*2],points[a*2+1]},{points[b*2],points[b*2+1]});
			}
		}
		coverage.Emit(evaluator,output); return;
	}
	std::vector<VectorPoint> triangle(3);
	for (int i = 0; i < elementCount; ++i) {
		for (int j = 0; j < 3; ++j) {
			const int index = indices[i*3+j];
			Require(index >= 0 && index < vertexCount,"invalid polygon output index");
			triangle[j] = {points[index*2],points[index*2+1]};
		}
		evaluator.Shape(triangle,output,options);
	}
}
void Validate(const VectorOptions& options) {
	Require(std::isfinite(options.widthDp) && std::isfinite(options.heightDp) && options.widthDp >= 0 && options.heightDp >= 0,"invalid vector layout extent");
	Require(std::isfinite(options.tolerancePixels) && options.tolerancePixels >= .01 && options.tolerancePixels <= 1,"curve tolerance must be 0.01..1 output pixels");
	Require(options.maximumVertices >= 3 && options.maximumVertices <= 1048576,"invalid vector vertex budget");
	if (options.pixelBounds) {
		const auto& b = *options.pixelBounds;
		Require(b.left >= -1000000 && b.top >= -1000000 && b.right <= 1000000 && b.bottom <= 1000000 && b.left <= b.right && b.top <= b.bottom,"invalid coverage pixel bounds");
	}
	for (double value : {options.transform.a,options.transform.b,options.transform.c,options.transform.d,options.transform.tx,options.transform.ty})
		Require(std::isfinite(value),"non-finite vector transform");
}
} // namespace

bool VectorTransform::Inverse(VectorTransform& result) const {
	const double determinant = a*d-b*c;
	if (!std::isfinite(determinant) || std::abs(determinant) <= 1e-20) return false;
	result = {d/determinant,-b/determinant,-c/determinant,a/determinant,(c*ty-d*tx)/determinant,(b*tx-a*ty)/determinant};
	return true;
}
double VectorTransform::MaximumScale() const {
	const double s1 = a*a+b*b, s2 = c*c+d*d, cross = a*c+b*d;
	return std::sqrt(std::max(0.0,.5*(s1+s2+std::hypot(s1-s2,2*cross))));
}
bool TessellatePath(const VectorPath& path, const VectorOptions& requested, VectorMesh& output, std::string& diagnostic) {
	diagnostic.clear();
	try {
		Validate(requested);
		VectorOptions options = requested;
		options.antialias = requested.antialias && path.antialias;
		VectorMesh candidate;
		VectorTransform inverse;
		if (options.transform.Inverse(inverse)) {
			const auto contours = Flatten(options).Run(path);
			if (path.fill.type != PaintType::None) Fill(contours,path.fillRule,path.fill,options,candidate);
			if (path.stroke.paint.type != PaintType::None) {
				Require(std::isfinite(path.stroke.widthDp) && path.stroke.widthDp >= 0 && std::isfinite(path.stroke.minimumPixels) && path.stroke.minimumPixels >= 0 && std::isfinite(path.stroke.miterLimit) && path.stroke.miterLimit >= 1,"invalid stroke width, minimum pixel width or miter limit");
				const auto stroke = StrokeContours(contours,path.stroke,options);
				Fill(stroke,FillRule::NonZero,path.stroke.paint,options,candidate);
			}
		}
		output = std::move(candidate); return true;
	} catch (const Failure& error) { diagnostic = path.id+": "+error.message; }
	catch (const std::bad_alloc&) { diagnostic = path.id+": vector allocation failed"; }
	return false;
}
bool CoverConvexPolygon(const VectorPoint* points, size_t count, const VectorColour& colour,
	const VectorOptions& requested, VectorMesh& output, std::string& diagnostic) {
	diagnostic.clear();
	// Four corners turning one way are a simple convex shape; more could wind twice.
	if (!points || count < 3 || count > 4) return false;
	double area = 0, turn = 0;
	for (size_t i = 0; i < count; ++i) {
		const auto a = points[i], b = points[(i+1)%count], c = points[(i+2)%count];
		if (!Finite(a) || std::abs(a.x) > 1000000 || std::abs(a.y) > 1000000) return false;
		area += Cross(a,b);
		const double bend = Cross(b-a,c-b);
		if (std::abs(bend) <= 1e-12) continue; // collinear corners are still convex
		if (turn != 0 && (bend > 0) != (turn > 0)) return false;
		turn = bend;
	}
	if (turn == 0 || std::abs(area) <= 1e-12) { output = {}; return true; }
	try {
		Validate(requested);
		VectorOptions options = requested;
		options.transform = {}; // the points are output pixels already
		VectorPaint paint; paint.type = PaintType::Solid; paint.colour = colour;
		const Paint evaluator(paint,options);
		Coverage coverage(options);
		// Coverage counts the cells left of a boundary running down the screen,
		// so the inside is +1 when the shoelace area is positive (y down).
		for (size_t i = 0; i < count; ++i) {
			const auto& a = points[i]; const auto& b = points[(i+1)%count];
			if (area > 0) coverage.Edge(a,b); else coverage.Edge(b,a);
		}
		VectorMesh candidate;
		coverage.Emit(evaluator,candidate);
		output = std::move(candidate); return true;
	} catch (const Failure& error) { diagnostic = "convex polygon: "+error.message; }
	catch (const std::bad_alloc&) { diagnostic = "convex polygon: vector allocation failed"; }
	return false;
}
bool ResolveLinearMask(const VectorPath& path, const VectorOptions& options, LinearMask& result) {
	if (!path.antialias || !options.antialias || path.blend!=PathBlend::Normal ||
		path.stroke.paint.type!=PaintType::None || path.fill.type!=PaintType::Linear || path.fill.stops.size()!=3 ||
		path.fill.stops.front().at!=0 || path.fill.stops.back().at!=1 ||
		!(path.fill.stops[1].at>0 && path.fill.stops[1].at<1) ||
		path.commands.size()<4 || path.commands.size()>5 || path.commands.front().op!=PathOperation::Move ||
		path.commands.back().op!=PathOperation::Close) return false;
	LinearMask mask; const size_t count=path.commands.size()-1;
	for (size_t i=0;i<count;++i) {
		if (i && path.commands[i].op!=PathOperation::Line) return false;
		mask.points[i]=options.transform.Apply(path.commands[i].points[0].Resolve(options.widthDp,options.heightDp));
		if (!Finite(mask.points[i]) || std::abs(mask.points[i].x)>16384 || std::abs(mask.points[i].y)>16384) return false;
	}
	double sign=0;
	for (size_t i=0;i<count;++i) {
		const auto a=mask.points[i], b=mask.points[(i+1)%count], c=mask.points[(i+2)%count];
		const double cross=Cross(b-a,c-b);
		if (std::abs(cross)<1e-6 || (sign && (cross>0)!=(sign>0))) return false;
		sign=cross;
	}
	if (sign<0) std::reverse(mask.points.begin(),mask.points.begin()+count);
	if (count==3) mask.points[3]=mask.points[2];
	VectorTransform inverse;
	if (!options.transform.Inverse(inverse)) return false;
	const auto from=path.fill.from.Resolve(options.widthDp,options.heightDp);
	const auto direction=path.fill.to.Resolve(options.widthDp,options.heightDp)-from;
	const double length=Dot(direction,direction);
	if (!Finite(from) || !Finite(direction) || !(length>1e-20)) return false;
	mask.gradient={(direction.x*inverse.a+direction.y*inverse.b)/length,
		(direction.x*inverse.c+direction.y*inverse.d)/length,
		(direction.x*(inverse.tx-from.x)+direction.y*(inverse.ty-from.y))/length};
	for (double value:mask.gradient) if (!std::isfinite(static_cast<float>(value))) return false;
	for (size_t i=0;i<3;++i) {
		mask.alpha[i]=path.fill.stops[i].colour.a;
		// Vertex colours carry the constants without an extra parameter buffer.
		// Other authored stop values retain their full-precision CPU path.
		const double value=mask.alpha[i]*255;
		if (!std::isfinite(value) || value<0 || value>255 || std::abs(value-std::round(value))>1e-8) return false;
	}
	mask.middle=path.fill.stops[1].at;
	if (!(static_cast<float>(mask.middle)>0 && static_cast<float>(mask.middle)<1)) return false;
	result=mask; return true;
}
bool HitTestPaintedMesh(const VectorMesh& mesh, VectorPoint point) {
	if (!Finite(point)) return false;
	for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
		const auto& a = mesh.vertices[mesh.indices[i]];
		const auto& b = mesh.vertices[mesh.indices[i+1]];
		const auto& c = mesh.vertices[mesh.indices[i+2]];
		const double area = Cross({b.x-a.x,b.y-a.y},{c.x-a.x,c.y-a.y});
		if (!std::isfinite(area) || std::abs(area) <= 1e-20) continue;
		const double u = Cross(point-VectorPoint{a.x,a.y},{c.x-a.x,c.y-a.y})/area;
		const double v = Cross({b.x-a.x,b.y-a.y},point-VectorPoint{a.x,a.y})/area;
		if (u >= 0 && v >= 0 && u+v <= 1 && (1-u-v)*a.a+u*b.a+v*c.a > 0) return true;
	}
	return false;
}
bool HitTestPath(const VectorPath& path, const VectorOptions& options, VectorPoint point, bool& hit, std::string& diagnostic) {
	VectorMesh mesh;
	if (!Finite(point)) { diagnostic = path.id+": invalid hit-test coordinate"; return false; }
	auto geometricOptions = options;
	geometricOptions.antialias = false; // Partial-coverage pixel quads are not hit targets.
	if (!TessellatePath(path,geometricOptions,mesh,diagnostic)) return false;
	hit = false;
	for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
		const auto& a = mesh.vertices[mesh.indices[i]]; const auto& b = mesh.vertices[mesh.indices[i+1]]; const auto& c = mesh.vertices[mesh.indices[i+2]];
		const double ab = Cross({b.x-a.x,b.y-a.y},point-VectorPoint{a.x,a.y});
		const double bc = Cross({c.x-b.x,c.y-b.y},point-VectorPoint{b.x,b.y});
		const double ca = Cross({a.x-c.x,a.y-c.y},point-VectorPoint{c.x,c.y});
		if ((ab >= -1e-9 && bc >= -1e-9 && ca >= -1e-9) || (ab <= 1e-9 && bc <= 1e-9 && ca <= 1e-9)) { hit = true; break; }
	}
	return true;
}
} // namespace openq4::ui
