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

Load the plugin, and fly the mission once as fast as the machine can:

.. literalinclude:: ../../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: winch
   :end-before: # docs: end winch

Serve it
--------

Start the Core, and start the mission from the command line as an operator does. ``--watch`` follows it
to its end, which takes about 30 seconds:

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

===================================================  ========================================================
It says                                              Do
===================================================  ========================================================
``needs key 'winch.cable', which nothing declares``  Name the ``Io`` in the platform file: ``winch: {}``
``warning: no Io declares 'nav.current'``            Nothing, unless your mission uses that key
``input port 'cable' has no value``                  The ``Io`` is silent, or did not push when it was made
``built for Forge ABI <n>, this Core is <m>``        Build both images again, then the plugin
``node 'MoveCable' is already registered``           Two plugins in ``deploy/plugins/`` share it
``no saved tree is 'winch'``                         Copy it to ``deploy/trees/``, and restart the Core
===================================================  ========================================================
