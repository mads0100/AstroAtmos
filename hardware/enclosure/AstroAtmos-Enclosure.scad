// AstroAtmos common housing. Units: mm.
part = "base"; // [base,lid]

module base() {
    difference() {
        union() {
            translate([0, 0, 0]) cube([146, 86, 2.4]);
            translate([0, 0, 0]) cube([146, 2.4, 30]);
            translate([0, 83.6, 0]) cube([146, 2.4, 30]);
            translate([0, 0, 0]) cube([2.4, 86, 30]);
            translate([143.6, 0, 0]) cube([2.4, 86, 30]);
            translate([2.4, 55, 0]) cube([141.2, 2.4, 30]);
            translate([9, 4, 0]) cube([84, 2, 5.4]);
            translate([9, 52, 0]) cube([84, 2, 5.4]);
            translate([92, 5.5, 0]) cube([2, 47, 5.4]);
            translate([7, 6, 0]) cube([2.5, 7, 5.4]);
            translate([7, 45, 0]) cube([2.5, 7, 5.4]);
            translate([100, 7, 0]) cube([4.5, 28, 8.4]);
            translate([132, 7, 0]) cube([4.5, 28, 8.4]);
            translate([100, 7, 8.2]) cube([2, 28, 2.2]);
            translate([134.5, 7, 8.2]) cube([2, 28, 2.2]);
            translate([17, 62, 0]) cube([3, 18, 5.4]);
            translate([39, 62, 0]) cube([3, 18, 5.4]);
            translate([62, 62, 0]) cube([3, 18, 5.4]);
            translate([84, 62, 0]) cube([3, 18, 5.4]);
            translate([1.5, 1.5, 0]) cube([7, 7, 30]);
            translate([137.5, 1.5, 0]) cube([7, 7, 30]);
            translate([1.5, 77.5, 0]) cube([7, 7, 30]);
            translate([137.5, 77.5, 0]) cube([7, 7, 30]);
        }
        translate([-0.01, 15.99, 3.49]) cube([2.42, 28.02, 17.02]);
        translate([102.99, 54.99, 22.99]) cube([15.02, 2.42, 7.02]);
        translate([11.99, 83.59, 6.99]) cube([36.02, 2.42, 3.02]);
        translate([11.99, 83.59, 13.99]) cube([36.02, 2.42, 3.02]);
        translate([55.99, 83.59, 6.99]) cube([36.02, 2.42, 3.02]);
        translate([55.99, 83.59, 13.99]) cube([36.02, 2.42, 3.02]);
        translate([100.99, 83.59, 6.99]) cube([27.02, 2.42, 3.02]);
        translate([100.99, 83.59, 13.99]) cube([27.02, 2.42, 3.02]);
        translate([-0.01, 63.99, 7.99]) cube([2.42, 12.02, 4.02]);
        translate([143.59, 63.99, 7.99]) cube([2.42, 12.02, 4.02]);
        translate([9.99, 79.99, -0.01]) cube([10.02, 2.02, 2.42]);
        translate([95.99, 79.99, -0.01]) cube([10.02, 2.02, 2.42]);
        translate([3.69, 3.69, 19.99]) cube([2.62, 2.62, 10.02]);
        translate([139.69, 3.69, 19.99]) cube([2.62, 2.62, 10.02]);
        translate([3.69, 79.69, 19.99]) cube([2.62, 2.62, 10.02]);
        translate([139.69, 79.69, 19.99]) cube([2.62, 2.62, 10.02]);
    }
}

module lid() {
    difference() {
        union() {
            translate([0, 0, 0]) cube([150, 94, 2.4]);
            translate([0, 0, 0]) cube([150, 1.6, 6.4]);
            translate([0, 88.4, 0]) cube([150, 1.6, 6.4]);
            translate([0, 0, 0]) cube([1.6, 90, 6.4]);
            translate([148.4, 0, 0]) cube([1.6, 90, 6.4]);
        }
        translate([5.19, 5.19, -0.01]) cube([3.62, 3.62, 2.42]);
        translate([141.19, 5.19, -0.01]) cube([3.62, 3.62, 2.42]);
        translate([5.19, 81.19, -0.01]) cube([3.62, 3.62, 2.42]);
        translate([141.19, 81.19, -0.01]) cube([3.62, 3.62, 2.42]);
    }
}

if (part == "base") base();
if (part == "lid") lid();
