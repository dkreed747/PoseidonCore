Plugins and C++ clients are built in a second image, which has a compiler:

.. code-block:: sh

   docker pull "ghcr.io/dkreed747/poseidon-workbench:$(cat VERSION)"
   docker tag "ghcr.io/dkreed747/poseidon-workbench:$(cat VERSION)" poseidon-workbench

Or, if you built the first one:

.. code-block:: sh

   docker build -f docker/Dockerfile --target workbench -t poseidon-workbench .
