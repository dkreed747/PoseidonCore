The same client in C++
======================

The client of :doc:`first` once more, in C++. It uses the classes that Protobuf generates from Triton's
messages, and Zenoh's C++ API. How a request, a stop, following and catching up work is on that page.
CI follows this one, with the files in ``demo/client/cpp``.

Serve a Core
------------

You need Docker and a clone of the repository. From its root, start a Core with two missions in its
library, and build the workbench image, which has a compiler, Zenoh and Protobuf. The first time takes
several minutes, as it builds and tests the whole Core:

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

Without the image you need Protobuf, ``zenoh-c`` and ``zenoh-cpp`` on your machine, and in ``connect``
the address ``tcp/127.0.0.1:7447``.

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

Next: :doc:`reference`.
