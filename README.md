<!--
Keep this document short & concise,
linking to external resources instead of including content in-line.
See 'release/text/readme.html' for the end user read-me.
-->

Blender
=======

Blender is the free and open source 3D creation suite.
It supports the entirety of the 3D pipeline—modeling, rigging, animation, simulation, rendering, compositing,
motion tracking and video editing.

![Blender screenshot](https://code.blender.org/wp-content/uploads/2018/12/springrg.jpg "Blender screenshot")

Sculpt Extended
---------------

- [Windows native release and verification](doc/sculpt_extended/NATIVE_RELEASE_20261020.md)
- [Note condivise: audit del codice, difetti e ottimizzazioni](doc/sculpt_extended/CODE_REVIEW.md)

### Engineering knowledge and development handoff

Start here to resume BSE development in a new environment or with a different agent. The documentation distinguishes source inspection, static tests, native validation and production qualification.

- [Master documentation index](doc/sculpt_extended/BSE_MASTER_INDEX.md)
- [Resume development](doc/sculpt_extended/BSE_RESUME.md)
- [Evidence and validation register](doc/sculpt_extended/BSE_EVIDENCE_REGISTER.md)
- [Native symbol register](doc/sculpt_extended/BSE_SYMBOL_REGISTER.md)
- [Ownership, allocation provenance and lifecycle](doc/sculpt_extended/BSE_OWNERSHIP_CONTRACTS.md)
- [Serialization contracts](doc/sculpt_extended/BSE_SERIALIZATION.md)
- [B43 native geometry audit](doc/sculpt_extended/BSE_B43_NATIVE_DEEP_AUDIT.md)
- [Production and Blender 5.4 handoff](doc/sculpt_extended/PRODUCTION01_PORT54_HANDOFF.md)
- [Porting engineering register](doc/sculpt_extended/PORT54_ENGINEERING_REGISTER.md)
- [Donor delta inventory](doc/sculpt_extended/PORT54_AUDIT01_DONOR_DELTA.md)

Current audit baseline: `ef0be9876ca73d24fa7095eae109bed5062d27a9`. Documentation is incremental, not a declaration of production readiness. Preserve original master data and keep compensated subdivision publication gated until native evidence supports it.

Project Pages
-------------

- [Main Website](https://www.blender.org)
- [Reference Manual](https://docs.blender.org/manual/en/latest/index.html)
- [User Community](https://www.blender.org/community/)

Development
-----------

- [Build Instructions](https://developer.blender.org/docs/handbook/building_blender/)
- [Code Review & Bug Tracker](https://projects.blender.org)
- [Developer Forum](https://devtalk.blender.org)
- [Developer Documentation](https://developer.blender.org/docs/)


License
-------

Blender as a whole is licensed under the GNU General Public License, Version 3.
Individual files may have a different but compatible license.

See [blender.org/about/license](https://www.blender.org/about/license) for details.
