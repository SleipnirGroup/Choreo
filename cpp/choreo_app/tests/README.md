# Application tests

The native app tests cover variables/config publication, savable invalid drafts,
immutable snapshots and undo/redo, active-input validation, project-wide
identity, separate `.chex` persistence, missing files, path containment,
evaluated variable codegen, and coordinator serialization and notifications.

The Java renderer tests retain geometry, units, split metadata, generated-file
ownership, and atomic-write checks. Twist variables are no longer supported.

```sh
cmake -S cpp/choreo_app -B build/app
cmake --build build/app --config Release
ctest --test-dir build/app -C Release --output-on-failure \
  -R 'choreo_document_app|choreo_java_codegen'
```

The composition fixture supports document-first, app-first, and externally
provided dependency targets using the current expression module names.
