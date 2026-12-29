Fly it in a running Core
========================

The end of ``src/winch.cpp`` registers the nodes and the ``Io``. It replaces the closing line you added
for the tests:

.. literalinclude:: ../../../plugins/example/src/winch.cpp
   :language: cpp
   :start-after: // docs: register
   :end-before: // docs: end register

Build and test it with the two commands of :doc:`../first-plugin`.

A mission and a platform
------------------------

``winch.yaml``:

.. literalinclude:: ../../../plugins/example/winch.yaml
   :language: yaml

``winch-platform.yaml`` names the Ios that run. One that it leaves out does not:

.. literalinclude:: ../../../plugins/example/winch-platform.yaml
   :language: yaml

``track`` takes telemetry keys, not commands, that hold a number, a bool or a struct of only those.

Load the plugin, and fly the mission once *headless*: no operator, and as fast as the machine can.

.. literalinclude:: ../../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: winch
   :end-before: # docs: end winch

The winch does its work in ``send``, so it keeps up. An ``Io`` with a thread of its own cannot: a second
of the mission passes in a few milliseconds, its values are too old at once, and a node fails with
``has no value``. For such an ``Io``, add ``core: { real_time: true }`` to the platform file: the flight
then goes by the clock, as in a served Core.

Serve it
--------

Start the Core, take control of it, and start the mission from the command line as an operator does. Who
may take control is in ``deploy/config/authority.yaml``. ``--watch`` follows the mission to its end,
which takes about 30 seconds. It names each node by its number and its type, as ``poseidon tree winch``
does:

.. literalinclude:: ../../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: serve
   :end-before: # docs: end serve

Stop the Core:

.. literalinclude:: ../../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: down
   :end-before: # docs: end down

The Core keeps the last platform file for as long as ``PLATFORM`` is set. To go back, ``unset PLATFORM``
and delete the winch's files from the clone's ``deploy/plugins/``, ``deploy/config/`` and
``deploy/trees/``.

Change it
---------

**Stop the Core before you copy a plugin.** A new ``.so`` over one that is loaded kills the Core. So:
build and test, stop the Core, run the ``cp`` lines above, start it again. A new or changed file in
``deploy/trees/`` or ``deploy/config/`` also needs a restart.

When it does not work
---------------------

What goes wrong in flight is in what ``--watch`` prints. What a served Core refuses when it starts is in
its log. A headless Core prints both.

.. literalinclude:: ../../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: logs
   :end-before: # docs: end logs

===================================================  ==========================================================
It says                                              Do
===================================================  ==========================================================
``needs key 'winch.cable', which nothing declares``  Name the ``Io`` in the platform file: ``winch: {}``
``warning: no Io declares 'nav.current'``            Nothing, unless your mission uses that key
``input port 'cable' has no value``                  The ``Io`` is silent, did not push when it was made, or has
                                                     a thread of its own and flies headless without
                                                     ``real_time: true``
``which it does not declare as telemetry``           The ``Io`` pushed a key that is misspelt or another's. Add
                                                     it to the ``telemetry`` of its manifest, or push the right
                                                     one
``no Core answers at tcp/poseidon-core:7447``        Often the Core refused to start, for a setting or a plugin.
                                                     Read its log with the command above
``built for Forge ABI <n>, this Core is <m>``        The plugin and the Core are of two versions. Take or build
                                                     both images of one version, then build the plugin
``node 'Shuffle' is a composite``                    Only the Core has nodes with several children. Make it a
                                                     subtree of those, or a decorator over one
``node 'MoveCable' is already registered``           Another plugin has that name, and the line says which.
                                                     Rename yours
``type 'winch.Cable' is already registered, where``  Another plugin describes it differently. The line names
                                                     the field and that plugin. Share one header
``Io 'holoocean' and Io 'sim' both declare``         Two platforms are loaded, and no platform file says which
                                                     flies. Name one in the file, or take the other's ``.so``
                                                     out of ``deploy/plugins/``, or a surface vehicle's
                                                     out of ``deploy/surface/``
``no saved tree is 'winch'``                         Copy it to ``deploy/trees/``, and restart the Core
===================================================  ==========================================================
