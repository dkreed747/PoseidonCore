A first client in C++
=====================

The client of :doc:`first` once more. It uses the classes that Protobuf generates from Triton's
messages, and Zenoh's C++ API. That page explains how a request, a stop, following and catching up work,
and the functions have the same names here. CI follows this page, with the files in
``demo/client/cpp``.

Serve a Core
------------

You need Docker and a clone of the repository:

.. code-block:: sh

   git clone https://github.com/dkreed747/PoseidonCore
   cd PoseidonCore

From its root, start a Core with two missions in its library, and build the workbench image, which has a
compiler, Zenoh and Protobuf. The first time takes 10 to 15 minutes, as it builds and tests the whole
Core:

.. literalinclude:: ../../../demo/client/cpp/run.sh
   :language: sh
   :start-after: # docs: serve
   :end-before: # docs: end serve

Set up
------

Make a folder for the client, beside the clone, with the file that defines Triton's messages:

.. literalinclude:: ../../../demo/client/cpp/run.sh
   :language: sh
   :start-after: # docs: folder
   :end-before: # docs: end folder

``CMakeLists.txt`` generates the classes from it, and builds the client:

.. literalinclude:: ../../../demo/client/cpp/CMakeLists.txt
   :language: cmake

The client
----------

``client.cpp``:

.. literalinclude:: ../../../demo/client/cpp/client.cpp
   :language: cpp

Build it
--------

This shell function runs a command in the workbench image, in the client's folder and on the network of
the Core. Set it again in a new terminal, in the same folder:

.. literalinclude:: ../../../demo/client/cpp/run.sh
   :language: sh
   :start-after: # docs: workbench
   :end-before: # docs: end workbench

.. literalinclude:: ../../../demo/client/cpp/run.sh
   :language: sh
   :start-after: # docs: build
   :end-before: # docs: end build

Without the image you need a compiler with C++23, CMake, Ninja, Protobuf, ``zenoh-c`` and ``zenoh-cpp``
on your machine, and in ``connect`` the address ``tcp/127.0.0.1:7447``.

Fly a mission
-------------

``hop`` takes a few seconds, and ends with ``MISSION_STATE_SUCCEEDED``. :doc:`first` explains what is
printed:

.. literalinclude:: ../../../demo/client/cpp/run.sh
   :language: sh
   :start-after: # docs: start
   :end-before: # docs: end start

``first`` takes over a minute. Start it with ``workbench build/client start first``, and stop it from a
second terminal. The first terminal then ends with ``MISSION_STATE_STOPPED``:

.. literalinclude:: ../../../demo/client/cpp/run.sh
   :language: sh
   :start-after: # docs: stop
   :end-before: # docs: end stop

When you are done, stop the Core:

.. literalinclude:: ../../../demo/client/cpp/run.sh
   :language: sh
   :start-after: # docs: down
   :end-before: # docs: end down

When it does not work
---------------------

``no Core at poseidon-core:7447`` and Docker's ``network deploy_default not found`` both mean that the
Core is not up: start it as above. The rest is in :ref:`the table of the Python client
<client-does-not-work>`.

Next: :doc:`reference`.
