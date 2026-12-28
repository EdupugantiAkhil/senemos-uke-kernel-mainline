# Uke kernel patches

## Linux 7.4

The [cumulative patch](cumulative/linux-7.4/sm7675-uke.patch) applies to a
clean upstream Linux v7.4 tree. Use the [matching ARM64 configuration](cumulative/linux-7.4/arm64.config)
and the [driver checks](validation/linux-7.4/) for this snapshot.
The cumulative patch already includes the integrated subsystem changes.
Applying individual patches on top can duplicate changes.

## Subsystem patches

Look up patches by Linux subsystem. For example, [MSM graphics](drm/msm/),
[Iris video](media/iris/), [SSC sensors](iio/ssc/) and
[Qualcomm audio](sound/qdsp6/) each have a dedicated directory.
[Platform](platform/) contains changes that span multiple subsystems.

For new directories, use lowercase names with hyphens. Include the kernel
version when a patch depends on a specific source revision, as in
`input/touchscreen/nt36532-idle-7.3.9`.

## Release inputs

The [base series](series) and [release delta](release-delta.series) list
patches in application order for the corresponding RPM recipes.
Preserve filenames referenced by series files and archive manifests.
See the [source layout](../../docs/architecture/source-layout.md) for
packaging conventions.
