SUBDIRS := module user tests

all clean:
	@for dir in $(SUBDIRS); do $(MAKE) -C $$dir $@ || exit 1; done

.PHONY: all clean
