A behavior
==========

A behavior works over many ticks. This one winds a cable in or out. It belongs to a second plugin, for
a winch, that this page and the next four build in the folder of :doc:`../first-plugin`.

.. literalinclude:: ../../../plugins/example/src/winch.cpp
   :language: cpp
   :start-after: // docs: behavior
   :end-before: // docs: end behavior

- ``on_tick`` returns ``Running`` until the work is done. The Core ticks ten times a second, so never
  wait or sleep in it.
- ``Ref`` binds a port to a key of the platform unless the mission says otherwise. The keys here are
  the winch's, from :doc:`io`.
- **A command holds only for a short time, so write it in every tick.** To let go, stop writing: the
  ``Io`` then makes the winch safe, once the command is older than the key's max age. When a behavior is
  interrupted, its commands end at once. So it has nothing to clean up. Do not
  write a command in ``on_stop``.
- **A command belongs to one behavior.** It keeps the command until it ends, or until it has not written
  it for the key's max age. A second behavior that writes it while the first one runs fails, and the
  fault names both.
- A read of a key with no value fails the behavior, with a fault that names the key. A silent winch
  needs no code here. If the mission binds the port to another robot's key, there is no fault: being
  out of reach is normal.

The file
--------

``src/winch.cpp`` begins with these lines. Paste the behavior below them.

.. literalinclude:: ../../../plugins/example/src/winch.cpp
   :language: cpp
   :end-before: // docs: behavior

Test it
-------

``tests/winch_test.cpp``:

.. literalinclude:: ../../../plugins/example/tests/winch_test.cpp
   :language: cpp
   :end-before: // docs: behavior

.. literalinclude:: ../../../plugins/example/tests/winch_test.cpp
   :language: cpp
   :start-after: // docs: behavior
   :end-before: // docs: end behavior
   :append: }  // namespace

At the end of ``CMakeLists.txt``:

.. literalinclude:: ../../../plugins/example/CMakeLists.txt
   :language: cmake
   :start-after: # docs: winch
   :end-before: # docs: end winch

The source has no end yet. Until :doc:`fly` gives it one, close it with ``}  // namespace``. Build and
test it with the two commands of :doc:`../first-plugin`.

Reference: :cpp:class:`poseidon::Action`, :cpp:type:`poseidon::Check`.
