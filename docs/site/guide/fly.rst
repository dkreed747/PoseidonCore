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

When it does not work
---------------------

==================================================  =============================================
The Core says                                       Do
==================================================  =============================================
``warning: no Io declares 'winch.cable'``           Name the ``Io`` in the platform file, here
                                                    ``winch: {}``
``input port 'cable' has no value``                 The ``Io`` is silent, or did not push before its
                                                    constructor returned
``built for Forge ABI 12, this Core is 13``         Build both images again, then the plugin
``node 'MoveCable' is already registered``          Two plugins in ``deploy/plugins/`` share it
==================================================  =============================================
