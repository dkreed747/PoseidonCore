The robots of the team
======================

A robot with a link knows which others there are. Its Core keeps them in one key, ``$team.peers``, that a
node of yours reads like any other.

This condition succeeds while enough of them are in reach. It is one more plugin in the folder of
:doc:`../first-plugin`. ``src/crew.cpp``:

.. literalinclude:: ../../../plugins/example/src/crew.cpp
   :language: cpp

What a peer says
----------------

==============  ==================================================================================
Field           Is
==============  ==================================================================================
``number``      Its ``number`` in its platform file. The log calls it ``robot 3``
``id``,         Who it is, and the role of the mission it flies, empty without one. All three are
``name``,       as this robot last heard them directly, over a link whose frames have room for
``role``        them: about 40 bytes, and more for a long name. Empty until then
``silent_s``    Seconds since it last said anything, directly or through others
``direct``      This robot hears it itself. That is not in reach: ``path`` stays empty while the other
                does not hear this one
``path``        Empty while it is out of reach, which each link finds in its own time. ``latency_s`` is
                about how long a value takes to it, one way, by the best way there is
``mission``     ``Idle``, ``Running``, or ``Recovering`` while its fallback tree flies, as it last
                said. Empty: it has not said
``holder``      Who holds control of it, as it last said: the ``number`` in the authority file, and the
                ``name`` that this robot's own file has for it. Empty: nobody, or it has not said
==============  ==================================================================================

- **A robot that goes silent stays in the list**, as it last was, until this Core starts again. That is no
  fault. What it means is up to your mission.
- **To ask whether a peer is in reach, ask for its** ``path``. ``silent_s`` alone does not tell: by sound, with
  ten robots, half a minute without a word is nothing unusual.
- **An ID, a name or a role may be old when** ``direct`` **is false.** Other robots pass on that a peer is
  there, what it flies and who holds control of it, and not who it is: one that has taken another role since
  still shows the one before.
- **A holder without a name** has a number that this robot's authority file does not list, or the two files are
  known to differ, which the log says. Give all robots of a team the same list. One that has gone silent
  is still the holder, until another operator takes control.
- **A holder's name may be wrong while** ``id`` **is empty.** The two files are compared when a robot says who it
  is. One that is heard only through others, or over a link with small frames, has not. The same holds for
  one that has started again with another file, until it says anew who it is.
- A robot that has never been heard is not in the list. The list is empty at the start, without links, and in
  a headless flight.
- Two robots with one ``number`` are left out, and the log names the number.
- Where a peer is comes from a key that it shares: see ``$peer.<role>.<key>`` in :doc:`ports`.

Test it
-------

``tests/crew_test.cpp``:

.. literalinclude:: ../../../plugins/example/tests/crew_test.cpp
   :language: cpp

At the end of ``CMakeLists.txt``:

.. literalinclude:: ../../../plugins/example/CMakeLists.txt
   :language: cmake
   :start-after: # docs: crew
   :end-before: # docs: end crew

Use it
------

A mission that waits at its start until one other robot is there, and then drives out:

.. literalinclude:: ../../../plugins/example/crew.yaml
   :language: yaml

``peers`` is left out, as its default is the key. The wait ends: ``Retry`` asks once in a tick, ten times a
second, so after a minute without another robot it has failed 600 times, and the mission fails.

See it wait
-----------

The compose file has two Cores with a simulated radio between them. Start the first one alone. ``start``
returns at once, and the mission waits:

.. literalinclude:: ../../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: crew
   :end-before: # docs: end crew

Start the second one within that minute, and the first drives out. ``start --watch`` on a mission that
flies already only follows it, to ``mission crew succeeded``:

.. literalinclude:: ../../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: second
   :end-before: # docs: end second

Robots of your own need a link to each other: :doc:`link`.

Reference: :doc:`../forge/team`.
