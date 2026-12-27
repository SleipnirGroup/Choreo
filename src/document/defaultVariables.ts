export const DEFAULT_VARIABLES_SOURCE = `namespace config {
  mass: Mass = 150 lb;
  inertia: MoI = 6 kg*m^2;
  gearing: Number = 6.75;
  radius: Length = 2 in;
  cof: Number = 1.5;
  bumpers: Polygon = Polygon(Rectangle(34.5 in, 34.5 in));
  namespace swerve {
    positions: Polygon = Polygon(Rectangle(22.75 in, 22.75 in));
  }
  // The transitional generator uses freeSpeed and stallTorque directly;
  // current limits and motor constants are not yet modeled.
  namespace motor {
    freeSpeed: AngVel = 6000 RPM;
    stallTorque: Torque = 7.09 N*m;
    kT: KT = (7.09 N*m) / (366 A);
    k_V: KV = (12 V) / (6000 RPM);
    supplyLimit: Current = 80 A;
    statorLimit: Current = 60 A;
  }
}
`;
