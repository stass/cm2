(in-package 'cmi)

(eval-when (load eval compile)
  (setq *world-configuration*
        (list
         (make-cm-descriptor
          :name 'cm2emu
          :uccs 4
          :clock-speed :7-mhz
          :clock-delay :none
          :ucc-version 4
          :host-list '((cmfe 0) (cmfe 1) (cmfe 2) (cmfe 3))
          :property-list '(:ucc-cs-size 65536
                           :fpu-configuration :wtl3164
                           :fpu-uccs (0 1 2 3)
                           :cm-memory-size-k 1024
                           :cm2 t
                           :rev-3-nexus t)
          :sizes '(16384 16384 16384 16384)))))
