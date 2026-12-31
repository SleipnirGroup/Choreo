use crate::spec::trajectory::{ConstraintData, ConstraintIDX, ConstraintScope, Waypoint};

use super::{
    DifferentialGenerationTransformer, FeatureLockedTransformer, GenerationContext,
    MecanumGenerationTransformer, SwerveGenerationTransformer,
};
use trajoptlib::Translation2d;

fn fix_scope(idx: usize, removed_idxs: &[usize]) -> usize {
    let mut to_subtract: usize = 0;
    for removed in removed_idxs {
        if *removed < idx {
            to_subtract += 1;
        }
    }
    idx - to_subtract
}

pub struct ConstraintSetter {
    guess_points: Vec<usize>,
    constraint_idx: Vec<ConstraintIDX<f64>>,
    /// A vector of remaining waypoints matching the indexing scheme of
    /// constraint_idx
    waypoint_idx: Vec<Waypoint<f64>>,
}

impl ConstraintSetter {
    fn initialize(context: &GenerationContext) -> FeatureLockedTransformer<Self> {
        let mut guess_points: Vec<usize> = Vec::new();
        let mut constraint_idx = Vec::<ConstraintIDX<f64>>::new();
        let mut waypoint_idx = Vec::<Waypoint<f64>>::new();
        let num_wpts = context.params.waypoints.len();

        context
            .params
            .waypoints
            .iter()
            .enumerate()
            .for_each(|(idx, w)| {
                if w.is_initial_guess && !w.fix_heading && !w.fix_translation {
                    // filtered out, save the index
                    guess_points.push(idx);
                } else {
                    waypoint_idx.push(*w);
                }
            });

        for constraint in context.params.get_enabled_constraints() {
            let from = constraint.from.get_idx(num_wpts);
            let to = constraint.to.as_ref().and_then(|id| id.get_idx(num_wpts));
            // from and to are None if they did not point to a valid waypoint.
            match from {
                None => {}
                Some(from_idx) => {
                    let valid_wpt = to.is_none();
                    let valid_sgmt = to.is_some();
                    // Check for valid scope
                    if match constraint.data.scope() {
                        ConstraintScope::Waypoint => valid_wpt,
                        ConstraintScope::Segment => valid_sgmt,
                        ConstraintScope::Both => valid_wpt || valid_sgmt,
                    } {
                        let mut fixed_to = to;
                        let mut fixed_from = from_idx;
                        if let Some(to_idx) = to {
                            if to_idx < from_idx {
                                fixed_to = Some(from_idx);
                                fixed_from = to_idx;
                            }
                            if to_idx == from_idx {
                                if constraint.data.scope() == ConstraintScope::Segment {
                                    continue;
                                }
                                fixed_to = None;
                            }
                        }
                        constraint_idx.push(ConstraintIDX {
                            from: fixed_from,
                            to: fixed_to,
                            data: constraint.data,
                            enabled: constraint.enabled,
                        });
                    }
                }
            };
        }

        FeatureLockedTransformer::always(Self {
            guess_points,
            constraint_idx,
            waypoint_idx,
        })
    }
}

impl SwerveGenerationTransformer for ConstraintSetter {
    fn initialize(context: &GenerationContext) -> FeatureLockedTransformer<Self> {
        Self::initialize(context)
    }

    fn transform(&self, generator: &mut trajoptlib::SwerveTrajectoryGenerator) {
        for constraint in &self.constraint_idx {
            let from = fix_scope(constraint.from, &self.guess_points);
            let to_opt = constraint.to.map(|idx| fix_scope(idx, &self.guess_points));
            match constraint.data {
                ConstraintData::PointAt {
                    x,
                    y,
                    tolerance,
                    flip,
                } => match to_opt {
                    None => generator.wpt_point_at(from, Translation2d { x, y }, tolerance, flip),
                    Some(to) => {
                        generator.sgmt_point_at(from, to, Translation2d { x, y }, tolerance, flip)
                    }
                },
                ConstraintData::MaxVelocity { max } => match to_opt {
                    None => generator.wpt_linear_velocity_max_magnitude(from, max),
                    Some(to) => generator.sgmt_linear_velocity_max_magnitude(from, to, max),
                },
                ConstraintData::MaxAcceleration { max } => match to_opt {
                    None => generator.wpt_linear_acceleration_max_magnitude(from, max),
                    Some(to) => generator.sgmt_linear_acceleration_max_magnitude(from, to, max),
                },
                ConstraintData::MaxAngularVelocity { max } => match to_opt {
                    None => generator.wpt_angular_velocity_max_magnitude(from, max),
                    Some(to) => generator.sgmt_angular_velocity_max_magnitude(from, to, max),
                },
                ConstraintData::StopPoint {} => {
                    if to_opt.is_none() {
                        generator.wpt_linear_velocity_max_magnitude(from, 0.0f64);
                        generator.wpt_angular_velocity_max_magnitude(from, 0.0f64);
                    }
                }
                ConstraintData::KeepInCircle { x, y, r } => match to_opt {
                    None => generator.wpt_keep_in_circle(from, Translation2d { x, y }, r),
                    Some(to) => generator.sgmt_keep_in_circle(from, to, Translation2d { x, y }, r),
                },
                ConstraintData::KeepInRectangle { x, y, w, h } => {
                    let field_points = vec![
                        Translation2d { x, y },
                        Translation2d { x: x + w, y },
                        Translation2d { x: x + w, y: y + h },
                        Translation2d { x, y: y + h },
                    ];
                    match to_opt {
                        None => generator.wpt_keep_in_polygon(from, field_points),
                        Some(to) => generator.sgmt_keep_in_polygon(from, to, field_points),
                    }
                }
                ConstraintData::KeepInLane { tolerance } => {
                    if let Some(idx_to) = to_opt
                        && let Some(wpt_from) = self.waypoint_idx.get(from)
                        && let Some(wpt_to) = self.waypoint_idx.get(idx_to)
                    {
                        generator.sgmt_keep_in_lane(
                            from,
                            idx_to,
                            Translation2d {
                                x: wpt_from.x,
                                y: wpt_from.y,
                            },
                            Translation2d {
                                x: wpt_to.x,
                                y: wpt_to.y,
                            },
                            tolerance,
                        );
                    }
                }
                ConstraintData::KeepOutCircle { x, y, r } => match to_opt {
                    None => generator.wpt_keep_out_circle(from, Translation2d { x, y }, r),
                    Some(to) => generator.sgmt_keep_out_circle(from, to, Translation2d { x, y }, r),
                },
            };
        }
    }
}

impl DifferentialGenerationTransformer for ConstraintSetter {
    fn initialize(context: &GenerationContext) -> FeatureLockedTransformer<Self> {
        Self::initialize(context)
    }

    fn transform(&self, generator: &mut trajoptlib::DifferentialTrajectoryGenerator) {
        for constraint in &self.constraint_idx {
            let from = fix_scope(constraint.from, &self.guess_points);
            let to_opt = constraint.to.map(|idx| fix_scope(idx, &self.guess_points));
            match constraint.data {
                ConstraintData::PointAt {
                    x,
                    y,
                    tolerance,
                    flip,
                } => {
                    if to_opt.is_none() {
                        generator.wpt_point_at(from, Translation2d { x, y }, tolerance, flip)
                    }
                }
                ConstraintData::MaxVelocity { max } => match to_opt {
                    None => generator.wpt_linear_velocity_max_magnitude(from, max),
                    Some(to) => generator.sgmt_linear_velocity_max_magnitude(from, to, max),
                },
                ConstraintData::MaxAcceleration { max } => match to_opt {
                    None => generator.wpt_linear_acceleration_max_magnitude(from, max),
                    Some(to) => generator.sgmt_linear_acceleration_max_magnitude(from, to, max),
                },
                ConstraintData::MaxAngularVelocity { max } => match to_opt {
                    None => generator.wpt_angular_velocity_max_magnitude(from, max),
                    Some(to) => generator.sgmt_angular_velocity_max_magnitude(from, to, max),
                },
                ConstraintData::StopPoint {} => {
                    if to_opt.is_none() {
                        generator.wpt_linear_velocity_max_magnitude(from, 0.0f64);
                        generator.wpt_angular_velocity_max_magnitude(from, 0.0f64);
                    }
                }
                ConstraintData::KeepInCircle { x, y, r } => match to_opt {
                    None => generator.wpt_keep_in_circle(from, Translation2d { x, y }, r),
                    Some(to) => generator.sgmt_keep_in_circle(from, to, Translation2d { x, y }, r),
                },
                ConstraintData::KeepInRectangle { x, y, w, h } => {
                    let field_points = vec![
                        Translation2d { x, y },
                        Translation2d { x: x + w, y },
                        Translation2d { x: x + w, y: y + h },
                        Translation2d { x, y: y + h },
                    ];
                    match to_opt {
                        None => generator.wpt_keep_in_polygon(from, field_points),
                        Some(to) => generator.sgmt_keep_in_polygon(from, to, field_points),
                    }
                }
                ConstraintData::KeepInLane { tolerance } => {
                    if let Some(idx_to) = to_opt
                        && let Some(wpt_from) = self.waypoint_idx.get(from)
                        && let Some(wpt_to) = self.waypoint_idx.get(idx_to)
                    {
                        generator.sgmt_keep_in_lane(
                            from,
                            idx_to,
                            Translation2d {
                                x: wpt_from.x,
                                y: wpt_from.y,
                            },
                            Translation2d {
                                x: wpt_to.x,
                                y: wpt_to.y,
                            },
                            tolerance,
                        );
                    }
                }
                ConstraintData::KeepOutCircle { x, y, r } => match to_opt {
                    None => generator.wpt_keep_out_circle(from, Translation2d { x, y }, r),
                    Some(to) => generator.sgmt_keep_out_circle(from, to, Translation2d { x, y }, r),
                },
            };
        }
    }
}

impl MecanumGenerationTransformer for ConstraintSetter {
    fn initialize(context: &GenerationContext) -> FeatureLockedTransformer<Self> {
        Self::initialize(context)
    }

    fn transform(&self, generator: &mut trajoptlib::MecanumTrajectoryGenerator) {
        for constraint in &self.constraint_idx {
            let from = fix_scope(constraint.from, &self.guess_points);
            let to_opt = constraint.to.map(|idx| fix_scope(idx, &self.guess_points));
            match constraint.data {
                ConstraintData::PointAt {
                    x,
                    y,
                    tolerance,
                    flip,
                } => match to_opt {
                    None => generator.wpt_point_at(from, Translation2d { x, y }, tolerance, flip),
                    Some(to) => {
                        generator.sgmt_point_at(from, to, Translation2d { x, y }, tolerance, flip)
                    }
                },
                ConstraintData::MaxVelocity { max } => match to_opt {
                    None => generator.wpt_linear_velocity_max_magnitude(from, max),
                    Some(to) => generator.sgmt_linear_velocity_max_magnitude(from, to, max),
                },
                ConstraintData::MaxAcceleration { max } => match to_opt {
                    None => generator.wpt_linear_acceleration_max_magnitude(from, max),
                    Some(to) => generator.sgmt_linear_acceleration_max_magnitude(from, to, max),
                },
                ConstraintData::MaxAngularVelocity { max } => match to_opt {
                    None => generator.wpt_angular_velocity_max_magnitude(from, max),
                    Some(to) => generator.sgmt_angular_velocity_max_magnitude(from, to, max),
                },
                ConstraintData::StopPoint {} => {
                    if to_opt.is_none() {
                        generator.wpt_linear_velocity_max_magnitude(from, 0.0f64);
                        generator.wpt_angular_velocity_max_magnitude(from, 0.0f64);
                    }
                }
                ConstraintData::KeepInCircle { x, y, r } => match to_opt {
                    None => generator.wpt_keep_in_circle(from, Translation2d { x, y }, r),
                    Some(to) => generator.sgmt_keep_in_circle(from, to, Translation2d { x, y }, r),
                },
                ConstraintData::KeepInRectangle { x, y, w, h } => {
                    let field_points = vec![
                        Translation2d { x, y },
                        Translation2d { x: x + w, y },
                        Translation2d { x: x + w, y: y + h },
                        Translation2d { x, y: y + h },
                    ];
                    match to_opt {
                        None => generator.wpt_keep_in_polygon(from, field_points),
                        Some(to) => generator.sgmt_keep_in_polygon(from, to, field_points),
                    }
                }
                ConstraintData::KeepInLane { tolerance } => {
                    if let Some(idx_to) = to_opt
                        && let Some(wpt_from) = self.waypoint_idx.get(from)
                        && let Some(wpt_to) = self.waypoint_idx.get(idx_to)
                    {
                        generator.sgmt_keep_in_lane(
                            from,
                            idx_to,
                            Translation2d {
                                x: wpt_from.x,
                                y: wpt_from.y,
                            },
                            Translation2d {
                                x: wpt_to.x,
                                y: wpt_to.y,
                            },
                            tolerance,
                        );
                    }
                }
                ConstraintData::KeepOutCircle { x, y, r } => match to_opt {
                    None => generator.wpt_keep_out_circle(from, Translation2d { x, y }, r),
                    Some(to) => generator.sgmt_keep_out_circle(from, to, Translation2d { x, y }, r),
                },
            };
        }
    }
}
