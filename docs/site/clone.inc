You need Docker, and a clone of the repository at its last release:

.. code-block:: sh

   git clone https://github.com/dkreed747/PoseidonCore
   cd PoseidonCore
   git checkout "v$(cat VERSION)"

Then take the image of that release, under the short name that every command uses:

.. code-block:: sh

   docker pull "ghcr.io/dkreed747/poseidon-core:$(cat VERSION)"
   docker tag "ghcr.io/dkreed747/poseidon-core:$(cat VERSION)" poseidon-core
   export CORE=poseidon-core  # plots are drawn with it too. Set it again in a new terminal

Or build it, in 5 to 10 minutes. On an ARM computer you have to, and after each change to Poseidon itself,
or the image from before flies:

.. code-block:: sh

   docker compose -f deploy/compose.yaml build
